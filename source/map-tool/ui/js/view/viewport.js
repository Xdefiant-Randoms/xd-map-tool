import * as THREE from '../vendor/three/three.module.min.js';
import { OrbitControls } from '../vendor/three/OrbitControls.js';
import { TransformControls } from '../vendor/three/TransformControls.js';
import { createMaterialLibrary } from './cod_materials.js';

const FLAG_BULLETS = 1;
const FLAG_PLAYERS = 2;
const CLICK_SLOP = 5;

export function createViewport(host, handlers = {}) {
  const renderer = new THREE.WebGLRenderer({ antialias: true, logarithmicDepthBuffer: true, preserveDrawingBuffer: false });
  renderer.setPixelRatio(window.devicePixelRatio);
  renderer.toneMapping = THREE.ACESFilmicToneMapping;
  renderer.outputColorSpace = THREE.SRGBColorSpace;
  renderer.shadowMap.enabled = false;
  renderer.shadowMap.type = THREE.PCFSoftShadowMap;
  renderer.domElement.tabIndex = 0;
  host.append(renderer.domElement);

  const scene = new THREE.Scene();
  scene.background = new THREE.Color(0x10151b);
  const camera = new THREE.PerspectiveCamera(65, 1, 0.05, 20000);
  camera.position.set(40, 30, 40);

  const orbit = new OrbitControls(camera, renderer.domElement);
  orbit.enableDamping = true;
  orbit.screenSpacePanning = true;
  orbit.zoomToCursor = true;

  const hemi = new THREE.HemisphereLight(0xcfdcff, 0x3a3328, 1.1);
  const sun = new THREE.DirectionalLight(0xfff1dc, 2.2);
  sun.position.set(-40, 80, 30);
  sun.castShadow = true;
  sun.shadow.mapSize.set(4096, 4096);
  sun.shadow.camera.left = sun.shadow.camera.bottom = -60;
  sun.shadow.camera.right = sun.shadow.camera.top = 60;
  sun.shadow.camera.near = 1;
  sun.shadow.camera.far = 400;
  sun.shadow.bias = -0.0004;
  sun.shadow.normalBias = 0.03;
  const sunDir = sun.position.clone().normalize();
  scene.add(hemi, sun, sun.target);

  function setLighting(l) {
    if (!l) return;
    const az = THREE.MathUtils.degToRad(l.sunAzimuth ?? 135);
    const el = THREE.MathUtils.degToRad(l.sunElevation ?? 50);
    sun.position.set(Math.cos(el) * Math.cos(az) * 100, Math.sin(el) * 100, -Math.cos(el) * Math.sin(az) * 100);
    sunDir.copy(sun.position).normalize();
    sun.intensity = l.sunIntensity ?? 2.2;
    const c = l.sunColor ?? [1, 0.95, 0.86];
    sun.color.setRGB(c[0], c[1], c[2], THREE.SRGBColorSpace);
    hemi.intensity = (l.ambient ?? 1.1) * 0.45;
    scene.environmentIntensity = (l.ambient ?? 1.1) * 0.7;
    renderer.toneMappingExposure = l.exposure ?? 1;
    const f = l.fogColor ?? [0.75, 0.78, 0.8];
    scene.fog = (l.fogDensity ?? 0) > 0 ? new THREE.FogExp2(new THREE.Color().setRGB(f[0], f[1], f[2], THREE.SRGBColorSpace), l.fogDensity) : null;
  }

  const sky = new THREE.Mesh(
    new THREE.BoxGeometry(1, 1, 1),
    new THREE.ShaderMaterial({
      uniforms: { sky: { value: null } },
      vertexShader: `
        varying vec3 vDirection;
        void main() {
          vDirection = position;
          vec4 clip = projectionMatrix * mat4(mat3(viewMatrix)) * vec4(position, 1.0);
          gl_Position = clip.xyww;
        }`,
      fragmentShader: `
        uniform samplerCube sky;
        varying vec3 vDirection;
        void main() {
          vec3 d = normalize(vDirection);
          gl_FragColor = textureCube(sky, vec3(d.x, -d.z, d.y));
          #include <tonemapping_fragment>
          #include <colorspace_fragment>
        }`,
      side: THREE.BackSide,
      depthWrite: false,
      depthTest: false,
      fog: false,
    }),
  );
  sky.frustumCulled = false;
  sky.renderOrder = -1000;
  sky.visible = false;
  scene.add(sky);

  const gradientShader = (clipToFar) => new THREE.ShaderMaterial({
    uniforms: {
      zenith: { value: new THREE.Color().setRGB(0.36, 0.55, 0.86, THREE.SRGBColorSpace) },
      horizon: { value: new THREE.Color().setRGB(0.82, 0.86, 0.9, THREE.SRGBColorSpace) },
      ground: { value: new THREE.Color().setRGB(0.55, 0.45, 0.33, THREE.SRGBColorSpace) },
    },
    vertexShader: `
      varying vec3 vDirection;
      void main() {
        vDirection = position;
        vec4 clip = projectionMatrix * mat4(mat3(viewMatrix)) * vec4(position, 1.0);
        gl_Position = ${clipToFar ? 'clip.xyww' : 'clip'};
      }`,
    fragmentShader: `
      uniform vec3 zenith;
      uniform vec3 horizon;
      uniform vec3 ground;
      varying vec3 vDirection;
      void main() {
        float y = normalize(vDirection).y;
        vec3 c = y > 0.0 ? mix(horizon, zenith, pow(y, 0.6)) : mix(horizon, ground, pow(-y, 0.35));
        gl_FragColor = vec4(c, 1.0);
        #include <tonemapping_fragment>
        #include <colorspace_fragment>
      }`,
    side: THREE.BackSide,
    depthWrite: false,
    depthTest: false,
    fog: false,
  });
  const gradientSky = new THREE.Mesh(new THREE.BoxGeometry(1, 1, 1), gradientShader(true));
  gradientSky.frustumCulled = false;
  gradientSky.renderOrder = -1001;
  scene.add(gradientSky);
  {
    const envScene = new THREE.Scene();
    envScene.add(new THREE.Mesh(new THREE.BoxGeometry(10, 10, 10), gradientShader(false)));
    const pmrem = new THREE.PMREMGenerator(renderer);
    scene.environment = pmrem.fromScene(envScene, 0, 0.1, 100).texture;
    pmrem.dispose();
  }

  const groups = {
    render: new THREE.Group(),
    models: new THREE.Group(),
    collision: new THREE.Group(),
    gameplay: new THREE.Group(),
    waypoints: new THREE.Group(),
    placed: new THREE.Group(),
  };
  for (const group of Object.values(groups)) scene.add(group);
  groups.collision.visible = false;
  const library = createMaterialLibrary(renderer);
  let skyWanted = true;

  function clearGroup(group, disposeMaterials = false) {
    for (const child of [...group.children]) {
      child.traverse?.((node) => {
        node.geometry?.dispose();
        if (disposeMaterials) node.material?.dispose?.();
      });
      group.remove(child);
    }
  }

  function colorAttribute(colors, material) {
    if (!colors || !material.vertexColors) return null;
    const copy = new Uint8Array(colors);
    if (!material.userData.vertexRgb) {
      for (let i = 0; i < copy.length; i += 4) copy[i] = copy[i + 1] = copy[i + 2] = 255;
    }
    return new THREE.BufferAttribute(copy, 4, true);
  }

  function setMaterials(info) {
    clearGroup(groups.render);
    clearGroup(groups.models);
    library.clear();
    library.setInfo(info);
    sky.visible = false;
    if (info?.$sky) {
      library.loadSky(info.$sky).then((cube) => {
        if (!cube) return;
        sky.material.uniforms.sky.value?.dispose();
        sky.material.uniforms.sky.value = cube;
        sky.visible = skyWanted;
      });
    }
  }

  function geometryFrom(part) {
    const geometry = new THREE.BufferGeometry();
    geometry.setAttribute('position', new THREE.BufferAttribute(part.positions, 3));
    geometry.setAttribute('normal', new THREE.BufferAttribute(part.normals, 3));
    geometry.setAttribute('uv', new THREE.BufferAttribute(part.uvs, 2));
    geometry.setIndex(new THREE.BufferAttribute(part.indices, 1));
    return geometry;
  }

  function setMesh(batches) {
    clearGroup(groups.render);
    const box = new THREE.Box3();
    for (const batch of batches) {
      const geometry = geometryFrom(batch);
      const material = library.get(batch.name);
      const colors = colorAttribute(batch.colors, material);
      if (colors) geometry.setAttribute('color', colors);
      geometry.computeBoundingBox();
      const mesh = new THREE.Mesh(geometry, material);
      mesh.name = batch.name;
      mesh.userData.material = batch.name;
      mesh.castShadow = mesh.receiveShadow = true;
      groups.render.add(mesh);
      box.union(geometry.boundingBox);
    }
    return box;
  }

  const culled = [];
  let detail = 0.004;
  let cullDirty = true;
  const lastCull = new THREE.Matrix4();
  let lastCullTime = 0;

  function setModels(models, kinds = {}) {
    clearGroup(groups.models);
    culled.length = 0;
    const matrix = new THREE.Matrix4();
    let total = 0;
    for (const model of models) {
      const count = model.matrices.length / 12;
      total += count;
      const local = new THREE.Box3();
      for (const part of model.meshes) {
        for (let i = 0; i < part.positions.length; i += 3) local.expandByPoint(new THREE.Vector3(part.positions[i], part.positions[i + 1], part.positions[i + 2]));
      }
      const localSphere = local.getBoundingSphere(new THREE.Sphere());
      const matrices = new Float32Array(count * 16);
      const spheres = new Float32Array(count * 4);
      const centre = new THREE.Vector3();
      for (let i = 0; i < count; i++) {
        const m = model.matrices.subarray(i * 12, i * 12 + 12);
        matrix.set(m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7], m[8], m[9], m[10], m[11], 0, 0, 0, 1);
        matrix.toArray(matrices, i * 16);
        centre.copy(localSphere.center).applyMatrix4(matrix);
        const scale = Math.hypot(m[0], m[4], m[8]);
        spheres.set([centre.x, centre.y, centre.z, localSphere.radius * scale], i * 4);
      }
      for (const part of model.meshes) {
        const geometry = geometryFrom(part);
        const material = library.get(part.material);
        const colors = colorAttribute(part.colors, material);
        if (colors) geometry.setAttribute('color', colors);
        const instanced = new THREE.InstancedMesh(geometry, material, count);
        instanced.instanceMatrix.array.set(matrices);
        instanced.instanceMatrix.needsUpdate = true;
        instanced.frustumCulled = false;
        instanced.name = model.name;
        instanced.userData.model = model.name;
        instanced.receiveShadow = true;
        instanced.castShadow = kinds[model.name] !== 'grass';
        groups.models.add(instanced);
        const grass = kinds[model.name] === 'grass';
        const clutter = kinds[model.name] !== undefined;
        culled.push({ mesh: instanced, matrices, spheres, count, scale: grass ? 8 : clutter ? 4 : 1 });
      }
    }
    cullDirty = true;
    return total;
  }

  const frustum = new THREE.Frustum();
  const projScreen = new THREE.Matrix4();
  const sphere = new THREE.Sphere();
  function cullInstances(force = false) {
    const now = performance.now();
    if (!force && !cullDirty && (now - lastCullTime < 200 || lastCull.equals(camera.matrixWorld))) return;
    lastCullTime = now;
    lastCull.copy(camera.matrixWorld);
    cullDirty = false;
    camera.updateMatrixWorld();
    projScreen.multiplyMatrices(camera.projectionMatrix, camera.matrixWorldInverse);
    frustum.setFromProjectionMatrix(projScreen);
    const cx = camera.position.x, cy = camera.position.y, cz = camera.position.z;
    for (const entry of culled) {
      const target = entry.mesh.instanceMatrix.array;
      const threshold = detail * entry.scale;
      let visible = 0;
      for (let i = 0; i < entry.count; i++) {
        const o = i * 4;
        const r = entry.spheres[o + 3];
        const dx = entry.spheres[o] - cx, dy = entry.spheres[o + 1] - cy, dz = entry.spheres[o + 2] - cz;
        const distance = Math.sqrt(dx * dx + dy * dy + dz * dz);
        if (distance > r && r / distance < threshold) continue;
        sphere.center.set(entry.spheres[o], entry.spheres[o + 1], entry.spheres[o + 2]);
        sphere.radius = r;
        if (!frustum.intersectsSphere(sphere)) continue;
        target.set(entry.matrices.subarray(i * 16, i * 16 + 16), visible * 16);
        visible++;
      }
      entry.mesh.count = visible;
      entry.mesh.instanceMatrix.needsUpdate = true;
    }
  }

  function setDetail(value) {
    detail = value;
    cullDirty = true;
  }

  function modelObject(model) {
    const group = new THREE.Group();
    for (const part of model.meshes) {
      const geometry = geometryFrom(part);
      const material = library.get(part.material);
      group.add(new THREE.Mesh(geometry, material));
    }
    return group;
  }

  function setCollision(parsed) {
    clearGroup(groups.collision, true);
    const byFlag = new Map();
    for (let t = 0; t < parsed.flags.length; t++) {
      const flag = parsed.flags[t] & (FLAG_BULLETS | FLAG_PLAYERS);
      if (!byFlag.has(flag)) byFlag.set(flag, []);
      byFlag.get(flag).push(parsed.indices[t * 3], parsed.indices[t * 3 + 1], parsed.indices[t * 3 + 2]);
    }
    const tint = { 3: 0xe2363f, 2: 0x4ba3ff, 1: 0xf0b34a };
    for (const [flag, list] of byFlag) {
      if (!flag) continue;
      const geometry = new THREE.BufferGeometry();
      geometry.setAttribute('position', new THREE.BufferAttribute(parsed.positions, 3));
      geometry.setIndex(list);
      const material = new THREE.MeshBasicMaterial({
        color: tint[flag] ?? 0x888888, transparent: true, opacity: 0.28, depthWrite: false, side: THREE.DoubleSide,
        polygonOffset: true, polygonOffsetFactor: -2, polygonOffsetUnits: -2,
      });
      const mesh = new THREE.Mesh(geometry, material);
      mesh.add(new THREE.LineSegments(new THREE.WireframeGeometry(geometry), new THREE.LineBasicMaterial({ color: tint[flag], transparent: true, opacity: 0.25 })));
      groups.collision.add(mesh);
    }
  }

  function setVisible(name, on) {
    if (name === 'sky') {
      skyWanted = on;
      sky.visible = on && !!sky.material.uniforms.sky.value;
      gradientSky.visible = on;
      return;
    }
    if (groups[name]) groups[name].visible = on;
  }

  let flyMode = false;
  const keys = new Set();
  let looking = false;
  let yaw = 0;
  let pitch = 0;

  function frameBox(box, padding = 1.2) {
    if (!box || box.isEmpty()) return;
    const centre = box.getCenter(new THREE.Vector3());
    const size = Math.max(box.getSize(new THREE.Vector3()).length() * padding, 2);
    orbit.target.copy(centre);
    camera.position.copy(centre).add(new THREE.Vector3(size * 0.45, size * 0.38, size * 0.45));
    camera.near = Math.max(0.02, size / 8000);
    camera.far = Math.max(5000, size * 300);
    camera.updateProjectionMatrix();
    orbit.update();
  }

  function setCameraMode(mode) {
    flyMode = mode === 'fly';
    orbit.enabled = !flyMode;
    if (flyMode) {
      const dir = new THREE.Vector3();
      camera.getWorldDirection(dir);
      yaw = Math.atan2(-dir.x, -dir.z);
      pitch = Math.asin(THREE.MathUtils.clamp(dir.y, -1, 1));
    } else {
      const dir = new THREE.Vector3();
      camera.getWorldDirection(dir);
      orbit.target.copy(camera.position).addScaledVector(dir, 12);
      orbit.update();
    }
    handlers.onCameraMode?.(flyMode ? 'fly' : 'orbit');
  }

  window.addEventListener('keydown', (e) => {
    if (e.target instanceof HTMLInputElement || e.target instanceof HTMLTextAreaElement || e.target instanceof HTMLSelectElement) return;
    keys.add(e.code);
  });
  window.addEventListener('keyup', (e) => keys.delete(e.code));
  window.addEventListener('blur', () => keys.clear());

  renderer.domElement.addEventListener('contextmenu', (e) => e.preventDefault());

  const raycaster = new THREE.Raycaster();
  raycaster.params.Points.threshold = 0.6;
  const pointer = new THREE.Vector2();
  let downAt = null;
  let tool = null;

  const gizmo = new TransformControls(camera, renderer.domElement);
  gizmo.setSize(0.85);
  scene.add(gizmo.getHelper());
  let gizmoTarget = null;
  let gizmoOptions = {};
  gizmo.addEventListener('dragging-changed', (event) => {
    orbit.enabled = !event.value && !flyMode;
    if (!event.value && gizmoTarget) handlers.onTransformCommit?.(gizmoTarget, gizmoOptions);
  });
  gizmo.addEventListener('objectChange', () => {
    if (gizmoOptions.yawOnly) {
      gizmoTarget.rotation.x = 0;
      gizmoTarget.rotation.z = 0;
    }
    handlers.onTransformLive?.(gizmoTarget, gizmoOptions);
  });

  function attach(object, options = {}) {
    gizmoTarget = object;
    gizmoOptions = options;
    gizmo.attach(object);
    applyGizmoMode();
  }

  function detach() {
    gizmoTarget = null;
    gizmo.detach();
  }

  let gizmoMode = 'translate';
  function applyGizmoMode() {
    const allowed = gizmoOptions.modes ?? ['translate'];
    const mode = allowed.includes(gizmoMode) ? gizmoMode : allowed[0];
    gizmo.setMode(mode);
    gizmo.showX = gizmo.showZ = !(mode === 'rotate' && gizmoOptions.yawOnly);
    gizmo.showY = true;
  }

  function setGizmoMode(mode) {
    gizmoMode = mode;
    if (gizmoTarget) applyGizmoMode();
    handlers.onGizmoMode?.(mode);
  }

  function setSnap(step) {
    gizmo.setTranslationSnap(step || null);
    gizmo.setRotationSnap(step ? THREE.MathUtils.degToRad(15) : null);
    gizmo.setScaleSnap(step ? 0.25 : null);
  }

  function setTool(next) {
    tool = next;
    renderer.domElement.style.cursor = tool ? 'crosshair' : '';
    handlers.onTool?.(tool);
  }

  function ray(event) {
    const rect = renderer.domElement.getBoundingClientRect();
    pointer.set(((event.clientX - rect.left) / rect.width) * 2 - 1, -((event.clientY - rect.top) / rect.height) * 2 + 1);
    raycaster.setFromCamera(pointer, camera);
    return raycaster;
  }

  function pickWorld(event) {
    const caster = ray(event);
    const targets = [groups.render, groups.models];
    if (groups.collision.visible) targets.push(groups.collision);
    const hits = caster.intersectObjects(targets.filter((g) => g.visible), true);
    const hit = hits.find((h) => !(h.object.material?.transparent && h.object.material.opacity < 0.5)) ?? hits[0];
    if (!hit) return null;
    const normal = hit.face ? hit.face.normal.clone().transformDirection(hit.object.matrixWorld) : new THREE.Vector3(0, 1, 0);
    return { point: hit.point.clone(), normal, object: hit.object, instanceId: hit.instanceId };
  }

  function pickEntity(event) {
    const caster = ray(event);
    const targets = [groups.gameplay, groups.waypoints, groups.placed].filter((g) => g.visible);
    for (const hit of caster.intersectObjects(targets, true)) {
      let node = hit.object;
      while (node && !node.userData.selection && !node.userData.pickIndex) node = node.parent;
      if (node?.userData.selection) return { selection: node.userData.selection, point: hit.point };
      if (hit.object.userData.pickList && hit.index !== undefined) {
        return { selection: hit.object.userData.pickList[hit.index], point: hit.point };
      }
    }
    return null;
  }

  renderer.domElement.addEventListener('pointerdown', (event) => {
    renderer.domElement.focus();
    downAt = { x: event.clientX, y: event.clientY, button: event.button };
    if (flyMode && event.button === 2) {
      looking = true;
      renderer.domElement.setPointerCapture(event.pointerId);
    }
  });

  renderer.domElement.addEventListener('pointermove', (event) => {
    if (looking) {
      yaw -= event.movementX * 0.0035;
      pitch = THREE.MathUtils.clamp(pitch - event.movementY * 0.0035, -1.55, 1.55);
    }
    handlers.onHover?.(event);
  });

  renderer.domElement.addEventListener('pointerup', (event) => {
    if (looking && event.button === 2) {
      looking = false;
      renderer.domElement.releasePointerCapture(event.pointerId);
    }
    if (!downAt || gizmo.dragging) return;
    const moved = Math.hypot(event.clientX - downAt.x, event.clientY - downAt.y);
    const button = downAt.button;
    downAt = null;
    if (moved > CLICK_SLOP || button !== 0) return;
    if (tool) {
      const hit = pickWorld(event);
      if (hit) tool.onPick?.(hit, event);
      return;
    }
    const entity = pickEntity(event);
    handlers.onPick?.(entity, event);
  });

  const clock = new THREE.Clock();
  let frames = 0;
  let fpsTime = 0;
  let paused = false;
  function tick() {
    const dt = Math.min(clock.getDelta(), 0.1);
    if (paused || host.offsetParent === null) return;
    if (flyMode) {
      const speed = (keys.has('ShiftLeft') || keys.has('ShiftRight') ? 40 : 10) * dt;
      const forward = new THREE.Vector3(-Math.sin(yaw) * Math.cos(pitch), Math.sin(pitch), -Math.cos(yaw) * Math.cos(pitch));
      const right = new THREE.Vector3(Math.cos(yaw), 0, -Math.sin(yaw));
      if (keys.has('KeyW')) camera.position.addScaledVector(forward, speed);
      if (keys.has('KeyS')) camera.position.addScaledVector(forward, -speed);
      if (keys.has('KeyD')) camera.position.addScaledVector(right, speed);
      if (keys.has('KeyA')) camera.position.addScaledVector(right, -speed);
      if (keys.has('KeyE')) camera.position.y += speed;
      if (keys.has('KeyQ')) camera.position.y -= speed;
      camera.lookAt(camera.position.clone().add(forward));
    } else {
      orbit.update();
    }
    cullInstances();
    const focus = flyMode ? camera.getWorldDirection(new THREE.Vector3()).multiplyScalar(30).add(camera.position) : orbit.target;
    sun.target.position.copy(focus);
    sun.position.copy(focus).addScaledVector(sunDir, 150);
    sun.target.updateMatrixWorld();
    renderer.render(scene, camera);
    frames++;
    fpsTime += dt;
    if (fpsTime >= 0.5) {
      handlers.onStats?.({ fps: Math.round(frames / fpsTime), camera: camera.position, calls: renderer.info.render.calls, triangles: renderer.info.render.triangles });
      frames = 0;
      fpsTime = 0;
    }
  }
  renderer.setAnimationLoop(tick);

  function resize() {
    const width = host.clientWidth;
    const height = host.clientHeight;
    if (!width || !height) return;
    renderer.setSize(width, height, false);
    camera.aspect = width / height;
    camera.updateProjectionMatrix();
  }
  new ResizeObserver(resize).observe(host);

  function capture(width = 960, height = 540) {
    renderer.render(scene, camera);
    const canvas = document.createElement('canvas');
    canvas.width = width;
    canvas.height = height;
    const ctx = canvas.getContext('2d');
    const src = renderer.domElement;
    const scale = Math.max(width / src.width, height / src.height);
    const w = src.width * scale;
    const h = src.height * scale;
    ctx.drawImage(src, (width - w) / 2, (height - h) / 2, w, h);
    return canvas.toDataURL('image/png');
  }

  function placementPoint() {
    const dir = new THREE.Vector3();
    camera.getWorldDirection(dir);
    const caster = new THREE.Raycaster(camera.position, dir, 0, 200);
    const hits = caster.intersectObjects([groups.render, groups.models], true);
    return hits[0]?.point.clone() ?? camera.position.clone().addScaledVector(dir, 10);
  }

  window.__mapTool = { THREE, camera, orbit, scene, groups, renderer };

  return {
    THREE, scene, camera, orbit, renderer, groups, library, gizmo,
    setMaterials, setMesh, setModels, modelObject, setCollision, setVisible, setLighting, setDetail,
    setPaused: (on) => { paused = on; },
    setWireframe: (on) => library.setWireframe(on),
    frameBox, setCameraMode, get cameraMode() { return flyMode ? 'fly' : 'orbit'; },
    attach, detach, get attached() { return gizmoTarget; }, setGizmoMode, get gizmoMode() { return gizmoMode; }, setSnap,
    setTool, get tool() { return tool; }, pickWorld, capture, placementPoint,
  };
}
