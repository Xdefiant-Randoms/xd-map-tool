import importlib
import json
import sys

import bpy

if ARGS["tools"] not in sys.path:
    sys.path.insert(0, ARGS["tools"])
import blender_scene as bs

importlib.reload(bs)

label = ARGS.get("label", "zombie")
slot = int(ARGS.get("slot", "0"))

window = bpy.context.window_manager.windows[0]
area = next(a for a in window.screen.areas if a.type == "VIEW_3D")
region = next(r for r in area.regions if r.type == "WINDOW")

with bpy.context.temp_override(window=window, area=area, region=region):
    if bpy.context.mode != "OBJECT":
        bpy.ops.object.mode_set(mode="OBJECT")
    scene = bpy.context.scene
    cube = bpy.data.objects.get("Cube")
    if cube is not None and cube.type == "MESH" and len(cube.data.vertices) == 8:
        bpy.data.objects.remove(cube, do_unlink=True)

    old = bpy.data.collections.get(label)
    if old is not None:
        for obj in list(old.objects):
            bpy.data.objects.remove(obj, do_unlink=True)
        bpy.data.collections.remove(old)
    for block in (bpy.data.meshes, bpy.data.armatures, bpy.data.materials):
        for item in list(block):
            if item.users == 0:
                block.remove(item)
    for image in bpy.data.images:
        if image.source == "FILE" and image.filepath:
            image.reload()
    coll = bpy.data.collections.new(label)
    scene.collection.children.link(coll)

    with open(ARGS["manifest"]) as f:
        manifest = json.load(f)
    arm, meshes = bs.build_character(manifest, title=label)
    for obj in [arm] + meshes:
        for c in list(obj.users_collection):
            c.objects.unlink(obj)
        coll.objects.link(obj)
    arm.location = (0.0, slot * 1.1, 0.0)
    if ARGS.get("pose", "bind") == "shamble":
        bs.pose_shamble(arm)

    for a in window.screen.areas:
        if a.type == "VIEW_3D":
            for space in a.spaces:
                if space.type == "VIEW_3D":
                    space.shading.type = "MATERIAL"
    bpy.ops.object.select_all(action="DESELECT")
    for obj in meshes:
        obj.select_set(True)
    bpy.context.view_layer.objects.active = meshes[0]
    bpy.ops.view3d.view_selected()
    bpy.ops.object.select_all(action="DESELECT")

print("loaded %s: %d meshes, %d bones" % (label, len(meshes), len(arm.data.bones)))
