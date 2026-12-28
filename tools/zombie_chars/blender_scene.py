import json
import math
import os
import sys

import bpy
import numpy as np
from mathutils import Matrix, Quaternion, Vector

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import castio

SCALE = 0.01
ALPHA_CLASSES = ("hair", "eyelash", "glass")


def arg(name, default=None):
    argv = sys.argv[sys.argv.index("--") + 1:]
    if name in argv:
        return argv[argv.index(name) + 1]
    return default


def flag(name):
    return name in sys.argv[sys.argv.index("--") + 1:]


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scene = bpy.context.scene
    scene.unit_settings.system = "METRIC"
    return scene


def build_armature(model, name):
    bones = model.first("skel").find("bone")
    arm = bpy.data.armatures.new(name)
    obj = bpy.data.objects.new(name, arm)
    bpy.context.collection.objects.link(obj)
    bpy.context.view_layer.objects.active = obj
    bpy.ops.object.mode_set(mode="EDIT")
    edit = []
    for b in bones:
        eb = arm.edit_bones.new(b.get("n"))
        eb.head = (0, 0, 0)
        eb.tail = (0, 0.03, 0)
        edit.append(eb)
    for eb, b in zip(edit, bones):
        parent = int(np.int32(b.get("p")[0]))
        wp = b.get("wp")[0]
        wr = b.get("wr")[0]
        rot = Quaternion((float(wr[3]), float(wr[0]), float(wr[1]), float(wr[2]))).to_matrix().to_4x4()
        if parent >= 0:
            eb.parent = edit[parent]
        eb.matrix = Matrix.Translation(Vector([float(c) for c in wp]) * SCALE) @ rot
    names = [eb.name for eb in edit]
    bpy.ops.object.mode_set(mode="OBJECT")
    return obj, names


def build_mesh(node, arm_obj, bone_names, material):
    name = node.get("n") or "mesh"
    vp = node.get("vp").astype(np.float64) * SCALE
    vn = node.get("vn")
    faces = node.get("f").astype(np.int64).reshape(-1, 3)
    a, b, c = vp[faces[:, 0]], vp[faces[:, 1]], vp[faces[:, 2]]
    fn = np.cross(b - a, c - a)
    agree = np.einsum("ij,ij->i", fn, vn[faces].sum(1))
    if (agree < 0).sum() > (agree > 0).sum():
        faces = faces[:, [0, 2, 1]]

    me = bpy.data.meshes.new(name)
    me.from_pydata(vp.tolist(), [], faces.tolist())
    uv = node.get("u0")
    if uv is not None:
        layer = me.uv_layers.new(name="UVMap")
        loops = np.empty(len(me.loops), np.int64)
        me.loops.foreach_get("vertex_index", loops)
        coords = uv[loops].astype(np.float32)
        coords[:, 1] = 1.0 - coords[:, 1]
        layer.data.foreach_set("uv", coords.ravel())
    me.polygons.foreach_set("use_smooth", np.ones(len(me.polygons), bool))
    me.update()
    try:
        me.normals_split_custom_set_from_vertices(vn.astype(np.float32).tolist())
    except Exception as exc:
        print("custom normals skipped for %s: %s" % (name, exc))

    obj = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(obj)
    if material is not None:
        me.materials.append(material)

    influences = int(node.get("mi")[0]) if node.get("mi") is not None else 0
    if influences and node.get("wb") is not None:
        wb = node.get("wb").astype(np.int64).reshape(-1, influences)
        wv = node.get("wv").reshape(-1, influences)
        groups = {}
        for vi in range(len(wb)):
            for k in range(influences):
                w = float(wv[vi, k])
                if w <= 0.0:
                    continue
                bone = int(wb[vi, k])
                group = groups.get(bone)
                if group is None:
                    group = groups[bone] = obj.vertex_groups.new(name=bone_names[bone])
                group.add((vi,), w, "ADD")
        mod = obj.modifiers.new("Armature", "ARMATURE")
        mod.object = arm_obj
    obj.parent = arm_obj
    return obj


def image_node(nodes, path, colour):
    tex = nodes.new("ShaderNodeTexImage")
    tex.image = bpy.data.images.load(path, check_existing=True)
    if not colour:
        tex.image.colorspace_settings.name = "Non-Color"
    return tex


def math_node(nodes, links, op, a, b=None, c=None, clamp=False):
    node = nodes.new("ShaderNodeMath")
    node.operation = op
    node.use_clamp = clamp
    for i, value in enumerate((a, b, c)):
        if value is None:
            continue
        if isinstance(value, (int, float)):
            node.inputs[i].default_value = value
        else:
            links.new(value, node.inputs[i])
    return node.outputs[0]


def packed_nodes(nodes, links, bsdf, info):
    maps = info.get("maps", {})
    kind = info.get("class", "gear")
    ao = None
    if "n" in maps:
        nrm = image_node(nodes, maps["n"], False)
        nrm.image.alpha_mode = "CHANNEL_PACKED"
        sep = nodes.new("ShaderNodeSeparateColor")
        links.new(nrm.outputs["Color"], sep.inputs["Color"])
        ao = sep.outputs["Blue"]
        x = math_node(nodes, links, "MULTIPLY_ADD", nrm.outputs["Alpha"], 2.0, -1.0)
        y = math_node(nodes, links, "MULTIPLY_ADD", sep.outputs["Green"], 2.0, -1.0)
        xx = math_node(nodes, links, "MULTIPLY", x, x)
        yy = math_node(nodes, links, "MULTIPLY", y, y)
        rest = math_node(nodes, links, "SUBTRACT", 1.0, math_node(nodes, links, "ADD", xx, yy), clamp=True)
        z = math_node(nodes, links, "MULTIPLY_ADD", math_node(nodes, links, "SQRT", rest), 0.5, 0.5)
        packed = nodes.new("ShaderNodeCombineColor")
        links.new(nrm.outputs["Alpha"], packed.inputs["Red"])
        links.new(sep.outputs["Green"], packed.inputs["Green"])
        links.new(z, packed.inputs["Blue"])
        nmap = nodes.new("ShaderNodeNormalMap")
        links.new(packed.outputs["Color"], nmap.inputs["Color"])
        links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
    if "d" in maps:
        base = image_node(nodes, maps["d"], True)
        colour = base.outputs["Color"]
        if ao is not None:
            mix = nodes.new("ShaderNodeMix")
            mix.data_type = "RGBA"
            mix.blend_type = "MULTIPLY"
            mix.inputs[0].default_value = float(info.get("ao", 0.7))
            links.new(colour, mix.inputs[6])
            links.new(ao, mix.inputs[7])
            colour = mix.outputs[2]
        links.new(colour, bsdf.inputs["Base Color"])
        if kind in ALPHA_CLASSES or info.get("alpha"):
            links.new(base.outputs["Alpha"], bsdf.inputs["Alpha"])
    if "m" in maps:
        mro = image_node(nodes, maps["m"], False)
        msep = nodes.new("ShaderNodeSeparateColor")
        links.new(mro.outputs["Color"], msep.inputs["Color"])
        links.new(msep.outputs["Red"], bsdf.inputs["Metallic"])
        links.new(msep.outputs["Green"], bsdf.inputs["Roughness"])
    if "e" in maps:
        emi = image_node(nodes, maps["e"], True)
        links.new(emi.outputs["Color"], bsdf.inputs["Emission Color"])
        bsdf.inputs["Emission Strength"].default_value = float(info.get("emission", 2.0))
    return {}


def build_material(name, info, plain=False):
    mat = bpy.data.materials.new(name)
    try:
        mat.use_nodes = True
    except Exception:
        pass
    tree = mat.node_tree
    nodes, links = tree.nodes, tree.links
    nodes.clear()
    out = nodes.new("ShaderNodeOutputMaterial")
    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    kind = info.get("class", "gear")
    bsdf.inputs["Roughness"].default_value = 0.6
    if plain:
        pbr = info.get("pbr", {})
    else:
        pbr = packed_nodes(nodes, links, bsdf, info)

    if plain and "base" in pbr:
        base = image_node(nodes, pbr["base"], True)
        if "orm" in pbr:
            orm = image_node(nodes, pbr["orm"], False)
            sep = nodes.new("ShaderNodeSeparateColor")
            links.new(orm.outputs["Color"], sep.inputs["Color"])
            links.new(sep.outputs["Green"], bsdf.inputs["Roughness"])
            links.new(sep.outputs["Blue"], bsdf.inputs["Metallic"])
        links.new(base.outputs["Color"], bsdf.inputs["Base Color"])
        if kind in ALPHA_CLASSES or info.get("alpha"):
            links.new(base.outputs["Alpha"], bsdf.inputs["Alpha"])
            mat.surface_render_method = "DITHERED"
    elif not plain and "d" in info.get("maps", {}):
        if kind in ALPHA_CLASSES or info.get("alpha"):
            mat.surface_render_method = "DITHERED"
    elif kind == "glass":
        bsdf.inputs["Base Color"].default_value = (0.02, 0.025, 0.03, 1.0)
        bsdf.inputs["Roughness"].default_value = 0.06
        bsdf.inputs["Alpha"].default_value = 0.3
        mat.surface_render_method = "DITHERED"
    else:
        bsdf.inputs["Base Color"].default_value = (0.16, 0.16, 0.17, 1.0)

    if "normal" in pbr:
        nrm = image_node(nodes, pbr["normal"], False)
        nmap = nodes.new("ShaderNodeNormalMap")
        links.new(nrm.outputs["Color"], nmap.inputs["Color"])
        links.new(nmap.outputs["Normal"], bsdf.inputs["Normal"])
    if "emissive" in pbr:
        emi = image_node(nodes, pbr["emissive"], True)
        links.new(emi.outputs["Color"], bsdf.inputs["Emission Color"])
        bsdf.inputs["Emission Strength"].default_value = float(info.get("emission", 2.0))
    if kind == "eye":
        bsdf.inputs["Roughness"].default_value = 0.08
    if kind in ("head", "skin") or info.get("sss"):
        bsdf.inputs["Subsurface Weight"].default_value = float(info.get("sss", 0.08))
        bsdf.inputs["Subsurface Radius"].default_value = (0.012, 0.006, 0.004)
    return mat


def build_character(manifest, title=None, plain=False):
    roots = castio.read_cast(manifest["cast"])
    model = castio.models(roots)[0]
    title = title or os.path.splitext(os.path.basename(manifest["cast"]))[0]
    arm_obj, bone_names = build_armature(model, title)
    materials = {}
    for mat in model.find("matl"):
        info = manifest["materials"].get(mat.get("n"), {})
        materials[mat.hash] = build_material(mat.get("n"), info, plain)
    meshes = []
    for node in model.find("mesh"):
        meshes.append(build_mesh(node, arm_obj, bone_names, materials.get(int(node.get("m")[0]))))
    return arm_obj, meshes


def bounds(meshes):
    lo = Vector((1e9, 1e9, 1e9))
    hi = Vector((-1e9, -1e9, -1e9))
    deps = bpy.context.evaluated_depsgraph_get()
    for obj in meshes:
        if obj.hide_render:
            continue
        ev = obj.evaluated_get(deps)
        for corner in ev.bound_box:
            p = ev.matrix_world @ Vector(corner)
            for i in range(3):
                lo[i] = min(lo[i], p[i])
                hi[i] = max(hi[i], p[i])
    return lo, hi


def pose_shamble(arm_obj):
    turns = {
        "Spine": (0, 9, 0), "Spine1": (4, 8, 3), "Spine2": (0, 8, 0), "Spine3": (-3, 6, -5),
        "Neck": (0, 12, 6), "Head": (12, -16, 12),
        "LeftArm": (34, 0, -72), "LeftForeArm": (0, 0, -30), "LeftHand": (0, 0, -18),
        "RightArm": (26, 0, 34), "RightForeArm": (0, 0, 46), "RightHand": (0, 0, 14),
        "LeftUpLeg": (0, -16, 0), "LeftLeg": (0, 22, 0),
        "RightUpLeg": (0, 8, 4), "RightLeg": (0, 12, 0),
    }
    for name, (rx, ry, rz) in turns.items():
        pb = arm_obj.pose.bones.get(name)
        if pb is None:
            continue
        rest = arm_obj.data.bones[name].matrix_local.to_3x3()
        world = (Matrix.Rotation(math.radians(rz), 3, "Z") @ Matrix.Rotation(math.radians(ry), 3, "Y")
                 @ Matrix.Rotation(math.radians(rx), 3, "X"))
        local = rest.inverted() @ world @ rest
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = local.to_quaternion()
    bpy.context.view_layer.update()


def light(name, kind, location, target, energy, colour, size):
    data = bpy.data.lights.new(name, kind)
    data.energy = energy
    data.color = colour
    if kind == "AREA":
        data.size = size
    obj = bpy.data.objects.new(name, data)
    bpy.context.collection.objects.link(obj)
    obj.location = location
    obj.rotation_euler = (Vector(target) - Vector(location)).to_track_quat("-Z", "Y").to_euler()
    return obj


def stage(scene, lo, hi):
    height = hi.z - lo.z
    mid = Vector(((lo.x + hi.x) / 2, (lo.y + hi.y) / 2, lo.z + height * 0.55))
    light("key", "AREA", (mid.x + 2.6, mid.y - 1.9, lo.z + height * 1.35), mid, 520, (1.0, 0.95, 0.88), 1.6)
    light("fill", "AREA", (mid.x + 2.2, mid.y + 2.6, lo.z + height * 0.7), mid, 150, (0.75, 0.85, 1.0), 2.4)
    light("rim", "AREA", (mid.x - 2.6, mid.y + 1.2, lo.z + height * 1.2), mid, 620, (0.85, 0.95, 1.0), 1.2)
    light("rim2", "AREA", (mid.x - 2.2, mid.y - 2.0, lo.z + height * 0.9), mid, 300, (1.0, 0.9, 0.8), 1.2)

    world = bpy.data.worlds.new("stage")
    scene.world = world
    try:
        world.use_nodes = True
    except Exception:
        pass
    bg = world.node_tree.nodes.get("Background")
    if bg is None:
        world.node_tree.nodes.clear()
        bg = world.node_tree.nodes.new("ShaderNodeBackground")
        out = world.node_tree.nodes.new("ShaderNodeOutputWorld")
        world.node_tree.links.new(bg.outputs[0], out.inputs[0])
    bg.inputs[0].default_value = (0.055, 0.06, 0.07, 1.0)
    bg.inputs[1].default_value = 1.0

    floor = bpy.data.meshes.new("floor")
    r = 6.0
    floor.from_pydata([(-r, -r, lo.z), (r, -r, lo.z), (r, r, lo.z), (-r, r, lo.z)], [], [(0, 1, 2, 3)])
    fobj = bpy.data.objects.new("floor", floor)
    bpy.context.collection.objects.link(fobj)
    fmat = bpy.data.materials.new("floor")
    try:
        fmat.use_nodes = True
    except Exception:
        pass
    fb = fmat.node_tree.nodes.get("Principled BSDF")
    if fb is not None:
        fb.inputs["Base Color"].default_value = (0.045, 0.047, 0.05, 1.0)
        fb.inputs["Roughness"].default_value = 0.55
    floor.materials.append(fmat)
    return fobj


VIEWS = {
    "front": (0, None, "body", (900, 1400)),
    "threeq": (38, None, "body", (900, 1400)),
    "side": (90, None, "body", (900, 1400)),
    "back": (180, None, "body", (900, 1400)),
    "threeq_back": (142, None, "body", (900, 1400)),
    "face": (0, None, "head", (1100, 1100)),
    "face_threeq": (40, None, "head", (1100, 1100)),
    "face_side": (-90, None, "head", (1100, 1100)),
    "bust": (25, None, "bust", (1100, 1100)),
    "hands": (20, None, "hands", (1100, 900)),
}


def frame_box(kind, lo, hi, arm_obj):
    if kind == "body":
        return lo, hi
    head = arm_obj.pose.bones.get("Head")
    if head is None:
        return lo, hi
    hp = arm_obj.matrix_world @ head.head
    top = hi.z
    if kind == "head":
        r = 0.17
        return Vector((hp.x - r, hp.y - r, hp.z - 0.10)), Vector((hp.x + r, hp.y + r, top + 0.02))
    if kind == "bust":
        r = 0.34
        return Vector((hp.x - r, hp.y - r, hp.z - 0.42)), Vector((hp.x + r, hp.y + r, top + 0.03))
    if kind == "hands":
        pts = [arm_obj.matrix_world @ arm_obj.pose.bones[n].head
               for n in ("LeftHand", "RightHand") if n in arm_obj.pose.bones]
        if not pts:
            return lo, hi
        a = Vector((min(p.x for p in pts) - 0.2, min(p.y for p in pts) - 0.2, min(p.z for p in pts) - 0.25))
        b = Vector((max(p.x for p in pts) + 0.3, max(p.y for p in pts) + 0.2, max(p.z for p in pts) + 0.2))
        return a, b
    return lo, hi


def render_views(scene, views, lo, hi, arm_obj, prefix):
    cam_data = bpy.data.cameras.new("cam")
    cam_data.lens = 85
    cam_data.clip_start = 0.05
    cam_data.clip_end = 100
    cam = bpy.data.objects.new("cam", cam_data)
    bpy.context.collection.objects.link(cam)
    scene.camera = cam
    written = []
    for name in views:
        yaw, _h, kind, (w, h) = VIEWS[name]
        a, b = frame_box(kind, lo, hi, arm_obj)
        centre = (a + b) / 2
        size_v = (b.z - a.z)
        size_h = max(b.x - a.x, b.y - a.y)
        scene.render.resolution_x = w
        scene.render.resolution_y = h
        fov_long = 2 * math.atan((cam_data.sensor_width * 0.5) / cam_data.lens)
        if h >= w:
            fov_v = fov_long
            fov_h = 2 * math.atan(math.tan(fov_long / 2) * w / h)
        else:
            fov_h = fov_long
            fov_v = 2 * math.atan(math.tan(fov_long / 2) * h / w)
        dist = max((size_v * 0.56) / math.tan(fov_v / 2), (size_h * 0.56) / math.tan(fov_h / 2)) + size_h * 0.5
        ang = math.radians(yaw)
        direction = Vector((math.cos(ang), -math.sin(ang), 0.06))
        cam.location = centre + direction.normalized() * dist
        cam.rotation_euler = (centre - cam.location).to_track_quat("-Z", "Y").to_euler()
        path = "%s_%s.png" % (prefix, name)
        scene.render.filepath = path
        bpy.ops.render.render(write_still=True)
        written.append(path)
        print("RENDERED", path)
    return written


def main():
    manifest_path = sys.argv[sys.argv.index("--") + 1]
    with open(manifest_path) as f:
        manifest = json.load(f)
    prefix = arg("--out")
    views = [v for v in arg("--views", "front,threeq,back,face").split(",") if v]
    scene = reset_scene()
    arm_obj, meshes = build_character(manifest, plain=flag("--plain"))
    hidden = [h for h in arg("--hide", "").lower().split(",") if h]
    for obj in meshes:
        if any(h in obj.name.lower() for h in hidden):
            obj.hide_render = True
            obj.hide_viewport = True
    if arg("--pose", "bind") == "shamble":
        pose_shamble(arm_obj)
    bpy.context.view_layer.update()
    lo, hi = bounds(meshes)
    print("BOUNDS", tuple(round(c, 3) for c in lo), tuple(round(c, 3) for c in hi))

    scene.render.engine = "CYCLES"
    scene.cycles.device = "CPU"
    scene.cycles.samples = int(arg("--samples", "48"))
    scene.cycles.use_denoising = True
    scene.cycles.max_bounces = 6
    scene.render.threads_mode = "FIXED"
    scene.render.threads = int(arg("--threads", "12"))
    scene.render.image_settings.file_format = "PNG"
    scene.render.resolution_percentage = int(arg("--percent", "100"))
    scene.render.film_transparent = False
    try:
        scene.view_settings.view_transform = "Standard"
    except Exception:
        pass

    if views:
        stage(scene, lo, hi)
        render_views(scene, views, lo, hi, arm_obj, prefix)

    blend_path = arg("--save-blend")
    glb_path = arg("--save-glb")
    fbx_path = arg("--save-fbx")
    if blend_path or glb_path or fbx_path:
        for pb in arm_obj.pose.bones:
            pb.rotation_mode = "QUATERNION"
            pb.rotation_quaternion = (1, 0, 0, 0)
    if blend_path:
        if not views:
            stage(scene, lo, hi)
        bpy.context.preferences.filepaths.save_version = 0
        bpy.ops.wm.save_as_mainfile(filepath=blend_path)
        bpy.ops.file.make_paths_relative()
        bpy.ops.wm.save_mainfile()
        print("SAVED", blend_path)
    if glb_path or fbx_path:
        for obj in list(bpy.data.objects):
            if obj.type in ("LIGHT", "CAMERA") or obj.name == "floor":
                bpy.data.objects.remove(obj, do_unlink=True)
        if glb_path:
            bpy.ops.export_scene.gltf(filepath=glb_path, export_format="GLB", export_yup=True,
                                      export_skins=True, export_animations=False)
            print("SAVED", glb_path)
        if fbx_path:
            bpy.ops.export_scene.fbx(filepath=fbx_path, add_leaf_bones=False, path_mode="COPY",
                                     embed_textures=True, bake_anim=False)
            print("SAVED", fbx_path)


if __name__ == "__main__":
    main()
