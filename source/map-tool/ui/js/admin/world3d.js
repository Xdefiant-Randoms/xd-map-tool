import * as THREE from '../vendor/three/three.module.min.js';
import { GLTFLoader } from '../vendor/three/GLTFLoader.js';
import { OrbitControls } from '../vendor/three/OrbitControls.js';
import { EDIT_COLORS, footprint, rotateHandle } from './world_edit.js';

export { loadCollision, parseXdcol } from './world_geo.js';

const FLAG_BULLETS = 1;
const FLAG_PLAYERS = 2;
const FLAG_SOFT_COVER = 4;
const CLICK_SLOP = 4;

const RAMP = [[0, [40, 52, 66]], [0.35, [78, 92, 104]], [0.65, [150, 150, 138]], [1, [232, 206, 158]]];

export function artUrl(uid) {
  return `/assets/scene/${encodeURIComponent(uid)}/scene.glb`;
}

let meshoptDecoder;
function loadMeshoptDecoder() {
  meshoptDecoder ??= import('../vendor/three/meshopt_decoder.module.js')
    .then(({ MeshoptDecoder }) => {
      MeshoptDecoder.ready.catch(() => {});
      return MeshoptDecoder;
    })
    .catch(() => null);
  return meshoptDecoder;
}

export async function loadArt(uid, onProgress) {
  const url = artUrl(uid);
  const progress = (event) => onProgress(event.loaded, event.loaded <= event.total ? event.total : 0);
  const loader = new GLTFLoader();
  const decoder = await loadMeshoptDecoder();
  if (decoder) loader.setMeshoptDecoder(decoder);
  let gltf;
  try {
    gltf = await loader.loadAsync(url, progress);
  } catch (error) {
    const raw = url.replace(/scene\.glb$/, 'scene.raw.glb');
    if (!(await fetch(raw, { method: 'HEAD', credentials: 'same-origin' }).then((r) => r.ok, () => false))) throw error;
    console.warn('compressed scene failed to load, using scene.raw.glb:', error);
    gltf = await loader.loadAsync(raw, progress);
  }
  gltf.scene.userData.base = url.replace(/scene\.glb$/, '');
  return gltf.scene;
}

const TERRAIN_LAYER_EDGE = 512;

const TERRAIN_FRAGMENT_HEADER = `
uniform sampler2D uTerrainA;
uniform sampler2D uTerrainB;
uniform sampler2D uTerrainC;
uniform highp sampler2DArray uTerrainAlbedo;
uniform vec2 uTerrainOrigin;
uniform float uTerrainCell;
uniform vec2 uTerrainSize;
uniform float uTerrainTile[32];
uniform vec2 uPlayMin;
uniform vec2 uPlayMax;
uniform vec3 uHazeColor;
uniform float uHazeStart;
uniform float uHazeWidth;
varying vec3 vTerrainWorld;

vec3 terrainLayer(float id, vec2 xz, vec2 gx, vec2 gy) {
  float tile = uTerrainTile[int(id + 0.5)];
  return textureGrad(uTerrainAlbedo, vec3(xz / tile, id), gx / tile, gy / tile).rgb;
}

vec3 terrainTexel(ivec2 p, vec2 xz, vec2 gx, vec2 gy) {
  p = clamp(p, ivec2(0), ivec2(uTerrainSize) - 1);
  vec3 ids = floor(texelFetch(uTerrainA, p, 0).rgb * 255.0 + 0.5);
  vec3 w = texelFetch(uTerrainB, p, 0).rgb;
  vec2 c = texelFetch(uTerrainC, p, 0).rg;
  float id3 = floor(c.r * 255.0 + 0.5);
  float sum = w.r + w.g + w.b + c.g;
  if (sum < 0.002) return terrainLayer(ids.r, xz, gx, gy); // no weights: slot 0 alone
  vec3 col = vec3(0.0);
  if (w.r > 0.0) col += terrainLayer(ids.r, xz, gx, gy) * w.r;
  if (w.g > 0.0) col += terrainLayer(ids.g, xz, gx, gy) * w.g;
  if (w.b > 0.0) col += terrainLayer(ids.b, xz, gx, gy) * w.b;
  if (c.g > 0.0) col += terrainLayer(id3, xz, gx, gy) * c.g;
  return col / sum;
}
`;

const TERRAIN_SPLAT = `
{
  vec2 xz = vTerrainWorld.xz;
  vec2 gx = dFdx(xz);
  vec2 gy = dFdy(xz);
  vec2 g = (xz - uTerrainOrigin) / uTerrainCell;
  ivec2 i0 = ivec2(floor(g));
  vec2 f = fract(g);
  vec3 s00 = terrainTexel(i0, xz, gx, gy);
  vec3 s10 = terrainTexel(i0 + ivec2(1, 0), xz, gx, gy);
  vec3 s01 = terrainTexel(i0 + ivec2(0, 1), xz, gx, gy);
  vec3 s11 = terrainTexel(i0 + ivec2(1, 1), xz, gx, gy);
  diffuseColor.rgb *= mix(mix(s00, s10, f.x), mix(s01, s11, f.x), f.y);
}
`;

const HAZE_START = 15;
const HAZE_WIDTH = 120;

async function setupTerrain(mesh, base, area = {}) {
  const info = mesh.userData.terrain;
  const dataLoader = new THREE.ImageBitmapLoader().setOptions({ imageOrientation: 'none', premultiplyAlpha: 'none', colorSpaceConversion: 'none' });
  const maps = await Promise.all(info.maps.map(async (uri) => {
    const texture = new THREE.Texture(await dataLoader.loadAsync(base + uri));
    texture.flipY = false;
    texture.minFilter = THREE.NearestFilter;
    texture.magFilter = THREE.NearestFilter;
    texture.generateMipmaps = false;
    texture.colorSpace = THREE.NoColorSpace;
    texture.needsUpdate = true;
    return texture;
  }));

  const edge = TERRAIN_LAYER_EDGE;
  const layers = info.layers;
  const data = new Uint8Array(edge * edge * 4 * layers.length);
  const canvas = document.createElement('canvas');
  canvas.width = edge;
  canvas.height = edge;
  const context = canvas.getContext('2d', { willReadFrequently: true });
  const imageLoader = new THREE.ImageBitmapLoader().setOptions({ imageOrientation: 'none' });
  for (let i = 0; i < layers.length; i++) {
    if (layers[i].albedo) {
      const bitmap = await imageLoader.loadAsync(base + layers[i].albedo);
      context.drawImage(bitmap, 0, 0, edge, edge);
      bitmap.close?.();
    } else {
      context.fillStyle = '#6b665a';
      context.fillRect(0, 0, edge, edge);
    }
    data.set(context.getImageData(0, 0, edge, edge).data, i * edge * edge * 4);
  }
  const albedo = new THREE.DataArrayTexture(data, edge, edge, layers.length);
  albedo.format = THREE.RGBAFormat;
  albedo.colorSpace = THREE.SRGBColorSpace;
  albedo.wrapS = albedo.wrapT = THREE.RepeatWrapping;
  albedo.generateMipmaps = true;
  albedo.minFilter = THREE.LinearMipmapLinearFilter;
  albedo.magFilter = THREE.LinearFilter;
  albedo.anisotropy = 8;
  albedo.needsUpdate = true;

  const tiles = new Array(32).fill(2);
  layers.forEach((layer, i) => { tiles[i] = layer.tile || 2; });
  const material = new THREE.MeshStandardMaterial({ roughness: 1, metalness: 0 });
  material.userData.textures = [...maps, albedo];
  material.onBeforeCompile = (shader) => {
    Object.assign(shader.uniforms, {
      uTerrainA: { value: maps[0] },
      uTerrainB: { value: maps[1] },
      uTerrainC: { value: maps[2] },
      uTerrainAlbedo: { value: albedo },
      uTerrainOrigin: { value: new THREE.Vector2(info.origin[0], info.origin[1]) },
      uTerrainCell: { value: info.cell },
      uTerrainSize: { value: new THREE.Vector2(info.size[0], info.size[1]) },
      uTerrainTile: { value: tiles },
      uPlayMin: { value: new THREE.Vector2(...(area.playMin || [-1e6, -1e6])) },
      uPlayMax: { value: new THREE.Vector2(...(area.playMax || [1e6, 1e6])) },
      uHazeColor: { value: new THREE.Color(area.haze ?? 0xc5d4e2) },
      uHazeStart: { value: HAZE_START },
      uHazeWidth: { value: HAZE_WIDTH },
    });
    shader.vertexShader = `varying vec3 vTerrainWorld;\n${shader.vertexShader.replace('#include <worldpos_vertex>',
      '#include <worldpos_vertex>\n\tvTerrainWorld = (modelMatrix * vec4(transformed, 1.0)).xyz;')}`;
    shader.fragmentShader = TERRAIN_FRAGMENT_HEADER + shader.fragmentShader
      .replace('#include <map_fragment>', TERRAIN_SPLAT)
      .replace('#include <fog_fragment>', `#include <fog_fragment>
  {
    vec2 outside = max(max(uPlayMin - vTerrainWorld.xz, vTerrainWorld.xz - uPlayMax), 0.0);
    float haze = smoothstep(uHazeStart, uHazeStart + uHazeWidth, length(outside));
    gl_FragColor.rgb = mix(gl_FragColor.rgb, uHazeColor, haze);
  }`);
  };
  mesh.material.dispose();
  mesh.material = material;
  mesh.receiveShadow = true;
}

function prepareArt(group, area) {
  const terrains = [];
  group.traverse((node) => {
    if (!node.isMesh) return;
    if (node.userData?.terrain) terrains.push(node);
    for (const material of [].concat(node.material)) {
      if (material.transparent) {
        material.depthWrite = false;
        material.polygonOffset = true;
        material.polygonOffsetFactor = -2;
        material.polygonOffsetUnits = -2;
      }
    }
  });
  return Promise.all(terrains.map((terrain) => setupTerrain(terrain, group.userData.base, area)
    .catch((error) => console.warn('terrain splat failed:', error))));
}

const hazardTime = { value: 0 };

function hazardMaterial(colour, { opacity = 0.5, dark = 0x1c0303, floorFade = 0.35, overlay = false, scale = 0.5, speed = 0.3 } = {}) {
  const material = new THREE.MeshBasicMaterial({
    color: colour, transparent: true, opacity, depthWrite: false, side: THREE.DoubleSide, toneMapped: false,
  });
  if (overlay) {
    Object.assign(material, { polygonOffset: true, polygonOffsetFactor: -1, polygonOffsetUnits: -4 });
  }
  material.onBeforeCompile = (shader) => {
    shader.uniforms.uHazardTime = hazardTime;
    shader.uniforms.uHazardDark = { value: new THREE.Color(dark) };
    shader.vertexShader = shader.vertexShader
      .replace('#include <common>', '#include <common>\nvarying vec3 vHazardWorld;')
      .replace('#include <begin_vertex>', '#include <begin_vertex>\n\tvHazardWorld = (modelMatrix * vec4(transformed, 1.0)).xyz;');
    shader.fragmentShader = shader.fragmentShader
      .replace('#include <common>', '#include <common>\nvarying vec3 vHazardWorld;\nuniform float uHazardTime;\nuniform vec3 uHazardDark;')
      .replace('#include <color_fragment>', `#include <color_fragment>
  {
    vec3 n = normalize(cross(dFdx(vHazardWorld), dFdy(vHazardWorld)));
    float s = (vHazardWorld.x + vHazardWorld.y + vHazardWorld.z) * ${scale.toFixed(3)} - uHazardTime * ${speed.toFixed(3)};
    float band = smoothstep(0.4, 0.6, abs(fract(s) * 2.0 - 1.0));
    float far = smoothstep(0.12, 0.4, fwidth(s));
    band = mix(band, 0.85, far);
    float wall = 1.0 - abs(n.y);
    float shade = 0.62 + 0.38 * abs(dot(n, normalize(vec3(0.45, 0.8, 0.35))));
    diffuseColor.rgb = mix(uHazardDark, diffuseColor.rgb, band) * shade;
    diffuseColor.a *= mix(0.4, 1.0, band) * mix(${floorFade.toFixed(3)}, 1.0, wall) * mix(1.0, 0.45, far);
  }`);
  };
  material.customProgramCacheKey = () => `hazard:${scale}:${speed}:${floorFade}`;
  return material;
}

function srgbToLinear(byte) {
  const c = byte / 255;
  return c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
}

function heightColours(positions, vertexCount) {
  const stride = Math.max(1, Math.floor(vertexCount / 200000));
  const sample = [];
  for (let i = 0; i < vertexCount; i += stride) sample.push(positions[i * 3 + 1]);
  sample.sort((a, b) => a - b);
  const low = sample[Math.floor(sample.length * 0.1)] ?? 0;
  const high = sample[Math.floor(sample.length * 0.99)] ?? 1;
  const span = Math.max(high - low, 1e-3);
  const stops = RAMP.map(([t, rgb]) => [t, rgb.map(srgbToLinear)]);
  const colours = new Float32Array(vertexCount * 3);
  for (let i = 0; i < vertexCount; i++) {
    const t = Math.min(1, Math.max(0, (positions[i * 3 + 1] - low) / span)) ** 0.75;
    let k = 1;
    while (k < stops.length - 1 && t > stops[k][0]) k++;
    const [t0, c0] = stops[k - 1];
    const [t1, c1] = stops[k];
    const f = (t - t0) / (t1 - t0 || 1);
    colours[i * 3] = c0[0] + (c1[0] - c0[0]) * f;
    colours[i * 3 + 1] = c0[1] + (c1[1] - c0[1]) * f;
    colours[i * 3 + 2] = c0[2] + (c1[2] - c0[2]) * f;
  }
  return colours;
}

function groupByFlags(indices, flags) {
  const first = flags[0];
  if (flags.every((f) => f === first)) return new Map([[first, indices]]);
  const counts = new Map();
  for (const f of flags) counts.set(f, (counts.get(f) || 0) + 1);
  const groups = new Map([...counts].map(([f, n]) => [f, { out: new Uint32Array(n * 3), at: 0 }]));
  for (let t = 0; t < flags.length; t++) {
    const group = groups.get(flags[t]);
    group.out.set(indices.subarray(t * 3, t * 3 + 3), group.at);
    group.at += 3;
  }
  return new Map([...groups].map(([f, g]) => [f, g.out]));
}

function flagTint(flag) {
  if (flag === (FLAG_BULLETS | FLAG_PLAYERS)) return null;
  if (flag === FLAG_BULLETS) return 0x7fb6ff;
  if (flag === FLAG_PLAYERS) return 0xffb46b;
  if (flag === FLAG_SOFT_COVER) return 0x8fe28a;
  return 0xff5a64;
}

function hazardTint(flag) {
  if (flag === FLAG_BULLETS) return 0x4ba3ff;
  if (flag === FLAG_PLAYERS) return 0xffa040;
  if (flag === FLAG_SOFT_COVER) return 0x45d06a;
  return 0xff2a1f;
}

function buildCollision(parsed, flags, shared) {
  shared.position ??= new THREE.BufferAttribute(parsed.positions, 3);
  shared.colour ??= new THREE.BufferAttribute(heightColours(parsed.positions, parsed.vertexCount), 3);
  const group = new THREE.Group();
  for (const [flag, indices] of groupByFlags(parsed.indices, flags)) {
    const geometry = new THREE.BufferGeometry();
    geometry.setAttribute('position', shared.position);
    geometry.setAttribute('color', shared.colour);
    geometry.setIndex(new THREE.BufferAttribute(indices, 1));
    geometry.computeBoundingSphere();
    let looks;
    if (flag === 0) {
      const ghost = new THREE.MeshBasicMaterial({ color: EDIT_COLORS.eraser, wireframe: true, transparent: true, opacity: 0.35, depthWrite: false, toneMapped: false });
      looks = { ramp: ghost, hazard: ghost };
    } else {
      const tint = flagTint(flag);
      looks = {
        ramp: new THREE.MeshLambertMaterial({ vertexColors: tint === null, color: tint ?? 0xffffff, flatShading: true, side: THREE.DoubleSide }),
        hazard: hazardMaterial(hazardTint(flag), { overlay: true, opacity: 0.55 }),
      };
    }
    const mesh = new THREE.Mesh(geometry, looks.ramp);
    mesh.userData.looks = looks;
    mesh.receiveShadow = true;
    group.add(mesh);
  }
  return group;
}

function buildRoutes(editor, routeColour) {
  const status = {
    walk: new THREE.Color(routeColour), edited: new THREE.Color(EDIT_COLORS.edited), special: new THREE.Color(0x2f6f74),
    rejected: new THREE.Color(EDIT_COLORS.rejected), removed: new THREE.Color(0x4b525c), hot: new THREE.Color(0xffffff),
  };
  const sel = editor.selection, hover = editor.hover;
  const same = (mark, r) => mark && mark.id === r.id && ((mark.kind === 'route' && r.source === 'edited') || (mark.kind === 'compiled' && r.source === 'compiled'));
  const list = editor.derived.routes.map((r) => {
    let colour = r.status === 'walk' ? (r.source === 'edited' ? status.edited : status.walk) : r.status === 'special' ? status.special : status.rejected;
    if (same(sel, r) || same(hover, r)) colour = status.hot;
    return [r.p, colour];
  });
  if (editor.mode === 'routes') for (const r of editor.derived.removed) list.push([r.p, status.removed]);
  let segments = 0;
  for (const [p] of list) segments += Math.max(0, p.length - 1);
  const points = new Float32Array(segments * 6);
  const colours = new Float32Array(segments * 6);
  let at = 0;
  for (const [p, colour] of list) {
    for (let i = 1; i < p.length; i++) {
      points.set([p[i - 1][0], p[i - 1][1] + 0.2, p[i - 1][2], p[i][0], p[i][1] + 0.2, p[i][2]], at);
      colours.set([colour.r, colour.g, colour.b, colour.r, colour.g, colour.b], at);
      at += 6;
    }
  }
  const geometry = new THREE.BufferGeometry();
  geometry.setAttribute('position', new THREE.BufferAttribute(points, 3));
  geometry.setAttribute('color', new THREE.BufferAttribute(colours, 3));
  return new THREE.LineSegments(geometry, new THREE.LineBasicMaterial({ vertexColors: true, toneMapped: false }));
}

function buildSpawns(spawns, colors) {
  const geometry = new THREE.ConeGeometry(0.45, 1.4, 12);
  geometry.rotateX(Math.PI);
  const mesh = new THREE.InstancedMesh(geometry, new THREE.MeshBasicMaterial(), Math.max(1, spawns.length));
  mesh.count = spawns.length;
  const matrix = new THREE.Matrix4();
  const alpha = new THREE.Color(colors.alpha);
  const bravo = new THREE.Color(colors.bravo);
  spawns.forEach((s, i) => {
    mesh.setMatrixAt(i, matrix.makeTranslation(s.p[0], s.p[1] + 0.9, s.p[2]));
    mesh.setColorAt(i, s.team === 1 ? bravo : alpha);
  });
  return mesh;
}

function buildVolumes(volumes, colors) {
  const box = new THREE.BoxGeometry(2, 2, 2);
  const edges = new THREE.EdgesGeometry(box);
  const groups = { kill: new THREE.Group(), water: new THREE.Group(), boundary: new THREE.Group(), fills: [] };
  for (const v of volumes) {
    const style = colors.volume[v.kind] || colors.volume.kill;
    const matrix = new THREE.Matrix4().makeBasis(
      new THREE.Vector3(...v.ax).multiplyScalar(v.h[0]),
      new THREE.Vector3(...v.ay).multiplyScalar(v.h[1]),
      new THREE.Vector3(...v.az).multiplyScalar(v.h[2]));
    matrix.setPosition(v.c[0], v.c[1], v.c[2]);
    const layer = v.kind === 'deep_water' ? 'water' : v.kind;
    const target = groups[layer] || groups.kill;
    const outline = new THREE.LineSegments(edges, new THREE.LineBasicMaterial({ color: style.solid }));
    outline.matrixAutoUpdate = false;
    outline.matrix.copy(matrix);
    target.add(outline);
    if (v.kind !== 'boundary') {
      const fill = new THREE.Mesh(box, new THREE.MeshBasicMaterial({
        color: style.solid, transparent: true, opacity: 0.12, depthWrite: false,
      }));
      fill.matrixAutoUpdate = false;
      fill.matrix.copy(matrix);
      target.add(fill);
      groups.fills.push(fill);
    }
  }
  return groups;
}

function sunForTime(seconds) {
  const hour = Number.isFinite(seconds) ? (seconds / 3600) % 24 : 14;
  if (hour >= 5 && hour <= 19) {
    const t = (hour - 5) / 14;
    const azimuth = Math.PI * (0.15 + 0.7 * t);
    const elevation = THREE.MathUtils.degToRad(10 + 62 * Math.sin(Math.PI * t));
    const warmth = 1 - Math.sin(Math.PI * t);
    return {
      direction: new THREE.Vector3(Math.cos(azimuth) * Math.cos(elevation), Math.sin(elevation), -Math.sin(azimuth) * Math.cos(elevation) * 0.8).normalize(),
      color: new THREE.Color(0xfff4e2).lerp(new THREE.Color(0xffb870), warmth * 0.6),
      intensity: 2.2 + 0.6 * (1 - warmth),
      sky: { top: 0x5f8fc4, horizon: new THREE.Color(0xc5d4e2).lerp(new THREE.Color(0xe8c8a8), warmth * 0.5).getHex(), ground: 0x7b7d72 },
      ambient: 1.7,
    };
  }
  return {
    direction: new THREE.Vector3(-0.35, 0.8, 0.45).normalize(),
    color: new THREE.Color(0xb9c9ff),
    intensity: 1.8,
    sky: { top: 0x1c2a44, horizon: 0x4a5a74, ground: 0x2e3238 },
    ambient: 1.3,
  };
}

function buildSky(radius, colours) {
  const material = new THREE.ShaderMaterial({
    side: THREE.BackSide,
    depthWrite: false,
    fog: false,
    uniforms: {
      top: { value: new THREE.Color(colours.top) },
      horizon: { value: new THREE.Color(colours.horizon) },
      ground: { value: new THREE.Color(colours.ground) },
    },
    vertexShader: `
      varying vec3 vDirection;
      void main() {
        vDirection = normalize(position);
        gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.0);
      }`,
    fragmentShader: `
      uniform vec3 top;
      uniform vec3 horizon;
      uniform vec3 ground;
      varying vec3 vDirection;
      void main() {
        float h = vDirection.y;
        vec3 colour = h > 0.0 ? mix(horizon, top, pow(h, 0.55)) : mix(horizon, ground, pow(-h, 0.35));
        gl_FragColor = vec4(colour, 1.0);
        #include <colorspace_fragment>
      }`,
  });
  const sky = new THREE.Mesh(new THREE.SphereGeometry(radius, 32, 16), material);
  sky.frustumCulled = false;
  sky.renderOrder = -1;
  return sky;
}

function labelTexture(text) {
  const font = '600 28px system-ui, sans-serif';
  const probe = document.createElement('canvas').getContext('2d');
  probe.font = font;
  const canvas = document.createElement('canvas');
  canvas.width = Math.ceil(probe.measureText(text).width) + 24;
  canvas.height = 40;
  const g = canvas.getContext('2d');
  g.fillStyle = 'rgba(8, 10, 13, .72)';
  g.beginPath();
  g.roundRect(0, 0, canvas.width, canvas.height, 8);
  g.fill();
  g.font = font;
  g.fillStyle = '#eef2f6';
  g.textBaseline = 'middle';
  g.fillText(text, 12, canvas.height / 2 + 1);
  const texture = new THREE.CanvasTexture(canvas);
  texture.colorSpace = THREE.SRGBColorSpace;
  return { texture, aspect: canvas.width / canvas.height };
}

function dotTexture() {
  const canvas = document.createElement('canvas');
  canvas.width = canvas.height = 64;
  const g = canvas.getContext('2d');
  g.beginPath();
  g.arc(32, 32, 28, 0, Math.PI * 2);
  g.fillStyle = '#ffffff';
  g.fill();
  g.beginPath();
  g.arc(32, 32, 21, 0, Math.PI * 2);
  g.fillStyle = '#c8c8c8';
  g.fill();
  const texture = new THREE.CanvasTexture(canvas);
  texture.colorSpace = THREE.SRGBColorSpace;
  return texture;
}

export function createMap3d(host, scene, parsed) {
  const renderer = new THREE.WebGLRenderer({ antialias: true });
  renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
  renderer.toneMapping = THREE.ACESFilmicToneMapping;
  host.append(renderer.domElement);
  renderer.domElement.setAttribute('aria-label', `3D collision of ${scene.map.name}`);

  const world = new THREE.Scene();
  world.background = new THREE.Color(scene.colors.background);
  const hemisphere = new THREE.HemisphereLight(0xdfe8f2, 0x2a2622, 1.7);
  world.add(hemisphere);

  const editor = scene.editor;
  const sharedAttributes = {};
  let mesh = buildCollision(parsed, parsed.flags, sharedAttributes);
  let erasersShown = '[]';
  let routes = buildRoutes(editor, scene.colors.route);
  const spawns = buildSpawns(scene.overlays.spawns, scene.colors);
  const volumes = buildVolumes(scene.overlays.volumes, scene.colors);
  const edits = new THREE.Group();
  world.add(mesh, routes, spawns, edits, volumes.kill, volumes.water, volumes.boundary);

  const [x0, z0, x1, z1] = scene.frame;
  const extent = Math.max(x1 - x0, z1 - z0, 20);

  renderer.shadowMap.enabled = true;
  renderer.shadowMap.type = THREE.PCFSoftShadowMap;
  renderer.shadowMap.autoUpdate = false;
  const centre = new THREE.Vector3((x0 + x1) / 2, scene.frameHeight ?? 0, (z0 + z1) / 2);
  const light = sunForTime(scene.map.timeOfDay);
  const sunDirection = light.direction;
  const sun = new THREE.DirectionalLight(light.color, light.intensity);
  hemisphere.intensity = light.ambient;
  const skyDome = buildSky(extent * 5, light.sky);
  world.add(skyDome);
  sun.position.copy(centre).addScaledVector(sunDirection, extent * 1.5);
  sun.target.position.copy(centre);
  sun.castShadow = true;
  sun.shadow.mapSize.set(4096, 4096);
  sun.shadow.bias = -0.0004;
  sun.shadow.normalBias = 0.03;
  const reach = extent * 0.65 + 20;
  Object.assign(sun.shadow.camera, { left: -reach, right: reach, top: reach, bottom: -reach, near: 1, far: extent * 4 });
  sun.shadow.camera.updateProjectionMatrix();
  world.add(sun, sun.target);
  const refreshShadows = () => { renderer.shadowMap.needsUpdate = true; };
  refreshShadows();
  world.fog = new THREE.Fog(scene.colors.background, extent * 1.6, extent * 4);
  const camera = new THREE.PerspectiveCamera(55, 1, 0.3, extent * 8);
  const controls = new OrbitControls(camera, renderer.domElement);
  controls.enableDamping = true;
  controls.dampingFactor = 0.12;
  controls.screenSpacePanning = false;
  controls.maxPolarAngle = Math.PI * 0.495;
  controls.listenToKeyEvents(window);
  controls.keyPanSpeed = 25;

  function fit() {
    const y = scene.frameHeight ?? 0;
    controls.target.set((x0 + x1) / 2, y, (z0 + z1) / 2);
    camera.position.set(controls.target.x, y + extent * 0.75, controls.target.z + extent * 0.75);
    controls.update();
  }

  let art = null;

  function disposeTree(root) {
    root.traverse((node) => {
      node.geometry?.dispose();
      if (node.material) {
        [].concat(node.material).forEach((m) => {
          m.map?.dispose();
          m.userData?.textures?.forEach((t) => t.dispose());
          m.dispose();
        });
      }
    });
  }

  const night = new THREE.Color(scene.colors.background);
  const horizon = new THREE.Color(light.sky.horizon);
  function applyLayers(shadows = true) {
    const { layers } = scene;
    const artShown = Boolean(art && layers.art);
    if (art) art.visible = layers.art;
    for (const fill of volumes.fills) fill.visible = !artShown;
    for (const child of mesh.children) child.material = artShown ? child.userData.looks.hazard : child.userData.looks.ramp;
    skyDome.visible = artShown;
    world.background = artShown ? null : night;
    world.fog.color.copy(artShown ? horizon : night);
    mesh.visible = layers.collision || editor.mode === 'collision';
    routes.visible = layers.routes || editor.mode === 'routes';
    spawns.visible = layers.spawns;
    volumes.kill.visible = layers.kill;
    volumes.water.visible = layers.water;
    volumes.boundary.visible = layers.boundary;
    if (shadows) refreshShadows();
  }

  const raycaster = new THREE.Raycaster();
  function onDoubleClick(event) {
    const box = renderer.domElement.getBoundingClientRect();
    if (editor.doubleClick(editView, event.clientX - box.left, event.clientY - box.top)) return;
    const pointer = new THREE.Vector2(((event.clientX - box.left) / box.width) * 2 - 1, -((event.clientY - box.top) / box.height) * 2 + 1);
    raycaster.setFromCamera(pointer, camera);
    const hit = raycaster.intersectObject(mesh, true)[0];
    if (!hit) return;
    const offset = camera.position.clone().sub(controls.target);
    controls.target.copy(hit.point);
    camera.position.copy(hit.point).add(offset.clampLength(4, extent));
  }
  renderer.domElement.addEventListener('dblclick', onDoubleClick);

  const observer = new ResizeObserver(() => {
    const width = Math.max(1, host.clientWidth);
    const height = Math.max(1, host.clientHeight);
    renderer.setSize(width, height, false);
    camera.aspect = width / height;
    camera.updateProjectionMatrix();
  });
  observer.observe(host);

  const canvas = renderer.domElement;
  canvas.tabIndex = 0;
  const keys = new Set();
  const fly = { on: false, yaw: 0, pitch: 0, drag: null };
  const clock = new THREE.Clock();
  const FLY_KEYS = new Set(['KeyW', 'KeyA', 'KeyS', 'KeyD', 'KeyQ', 'KeyE', 'KeyC', 'Space', 'ShiftLeft', 'ShiftRight']);
  canvas.addEventListener('keydown', (event) => {
    if (!fly.on || !FLY_KEYS.has(event.code)) return;
    keys.add(event.code);
    event.preventDefault();
  });
  canvas.addEventListener('keyup', (event) => keys.delete(event.code));
  canvas.addEventListener('blur', () => keys.clear());
  canvas.addEventListener('pointerdown', (event) => {
    canvas.focus();
    if (!fly.on || event.button !== 0) return;
    fly.drag = { x: event.clientX, y: event.clientY };
    canvas.setPointerCapture(event.pointerId);
  });
  canvas.addEventListener('pointermove', (event) => {
    if (!fly.on || !fly.drag) return;
    fly.yaw -= (event.clientX - fly.drag.x) * 0.0035;
    fly.pitch = Math.max(-1.5, Math.min(1.5, fly.pitch - (event.clientY - fly.drag.y) * 0.0035));
    fly.drag = { x: event.clientX, y: event.clientY };
  });
  canvas.addEventListener('pointerup', () => { fly.drag = null; });

  function flyForward() {
    return new THREE.Vector3(-Math.sin(fly.yaw) * Math.cos(fly.pitch), Math.sin(fly.pitch), -Math.cos(fly.yaw) * Math.cos(fly.pitch));
  }

  function setNavigation(mode) {
    const on = mode === 'fly';
    if (on === fly.on) return;
    fly.on = on;
    keys.clear();
    if (on) {
      const forward = controls.target.clone().sub(camera.position).normalize();
      fly.yaw = Math.atan2(-forward.x, -forward.z);
      fly.pitch = Math.asin(Math.max(-1, Math.min(1, forward.y)));
      controls.enabled = false;
      canvas.focus();
    } else {
      controls.target.copy(camera.position).addScaledVector(flyForward(), 25);
      controls.enabled = true;
    }
  }

  function stepFly(dt) {
    const forward = flyForward();
    const right = new THREE.Vector3(Math.cos(fly.yaw), 0, -Math.sin(fly.yaw));
    const move = new THREE.Vector3();
    if (keys.has('KeyW')) move.add(forward);
    if (keys.has('KeyS')) move.sub(forward);
    if (keys.has('KeyD')) move.add(right);
    if (keys.has('KeyA')) move.sub(right);
    if (keys.has('Space') || keys.has('KeyE')) move.y += 1;
    if (keys.has('KeyC') || keys.has('KeyQ')) move.y -= 1;
    const speed = keys.has('ShiftLeft') || keys.has('ShiftRight') ? 40 : 12;
    if (move.lengthSq() > 0) camera.position.addScaledVector(move.normalize(), speed * dt);
    camera.lookAt(camera.position.clone().add(forward));
  }

  const ray = new THREE.Raycaster();
  const scratch = new THREE.Vector3();

  function rayAt(sx, sy) {
    const box = canvas.getBoundingClientRect();
    ray.setFromCamera(new THREE.Vector2((sx / box.width) * 2 - 1, -(sy / box.height) * 2 + 1), camera);
    return ray.ray;
  }

  const editView = {
    project(x, y, z) {
      scratch.set(x, y, z).project(camera);
      if (scratch.z > 1 || scratch.z < -1) return null;
      const box = canvas.getBoundingClientRect();
      return [((scratch.x + 1) / 2) * box.width, ((1 - scratch.y) / 2) * box.height];
    },
    planeAt(sx, sy, y) {
      const r = rayAt(sx, sy);
      if (Math.abs(r.direction.y) < 1e-6) return null;
      const t = (y - r.origin.y) / r.direction.y;
      return t > 0 ? [r.origin.x + r.direction.x * t, y, r.origin.z + r.direction.z * t] : null;
    },
    groundAt(sx, sy, near) {
      const r = rayAt(sx, sy);
      const hit = editor.geo?.raycast(r.origin.toArray(), r.direction.toArray(), extent * 8);
      return hit ? hit.point : editView.planeAt(sx, sy, near);
    },
  };

  const editLook = {
    solid: hazardMaterial(EDIT_COLORS.solid, { opacity: 0.7, floorFade: 0.8 }),
    eraser: hazardMaterial(EDIT_COLORS.eraser, { opacity: 0.45, dark: 0x001a22, floorFade: 0.8 }),
    solidEdge: new THREE.LineBasicMaterial({ color: EDIT_COLORS.solid, toneMapped: false }),
    eraserEdge: new THREE.LineBasicMaterial({ color: EDIT_COLORS.eraser, toneMapped: false }),
    selectedEdge: new THREE.LineBasicMaterial({ color: 0xffffff, toneMapped: false }),
    draft: new THREE.LineBasicMaterial({ color: EDIT_COLORS.draft, toneMapped: false, depthTest: false }),
    handle: new THREE.MeshBasicMaterial({ color: 0xffffff, toneMapped: false, depthTest: false }),
    hotHandle: new THREE.MeshBasicMaterial({ color: EDIT_COLORS.draft, toneMapped: false, depthTest: false }),
    waypoint: new THREE.MeshBasicMaterial({ toneMapped: false }),
  };
  const unitBox = new THREE.BoxGeometry(2, 2, 2);
  const unitEdges = new THREE.EdgesGeometry(unitBox);
  const handleGeometry = new THREE.BoxGeometry(0.35, 0.35, 0.35);
  const waypointGeometry = new THREE.OctahedronGeometry(0.45);

  function lineGeometry(points, closed = false) {
    const list = closed ? [...points, points[0]] : points;
    return new THREE.BufferGeometry().setFromPoints(list.map((q) => new THREE.Vector3(q[0], q[1] + 0.05, q[2])));
  }

  function rebuildEdits() {
    for (const child of [...edits.children]) {
      edits.remove(child);
      if (child.isInstancedMesh) child.dispose();
      if (child.geometry !== unitBox && child.geometry !== unitEdges && child.geometry !== handleGeometry && child.geometry !== waypointGeometry) child.geometry?.dispose();
    }
    const showShapes = scene.layers.collision || editor.mode === 'collision';
    if (showShapes) {
      for (const shape of editor.state.shapes) {
        const eraser = shape.kind === 'eraser';
        const selected = editor.selection?.kind === 'shape' && editor.selection.id === shape.id;
        const hot = editor.hover?.kind === 'shape' && editor.hover.id === shape.id;
        const body = new THREE.Mesh(unitBox, eraser ? editLook.eraser : editLook.solid);
        const edge = new THREE.LineSegments(unitEdges, selected || hot ? editLook.selectedEdge : eraser ? editLook.eraserEdge : editLook.solidEdge);
        for (const node of [body, edge]) {
          node.position.set(shape.c[0], shape.c[1], shape.c[2]);
          node.scale.set(shape.h[0], shape.h[1], shape.h[2]);
          node.rotation.y = shape.yaw;
          node.renderOrder = 2;
          edits.add(node);
        }
      }
    }
    if (editor.mode === 'routes') {
      const waypoints = editor.derived.waypoints;
      const marks = new THREE.InstancedMesh(waypointGeometry, editLook.waypoint, Math.max(1, waypoints.length));
      marks.count = waypoints.length;
      const matrix = new THREE.Matrix4();
      const colour = new THREE.Color();
      waypoints.forEach((w, i) => {
        const hot = (editor.hover?.kind === 'waypoint' && editor.hover.id === w.uid) || (editor.selection?.kind === 'waypoint' && editor.selection.id === w.uid);
        marks.setMatrixAt(i, matrix.makeScale(hot ? 1.6 : 1, hot ? 1.6 : 1, hot ? 1.6 : 1).setPosition(w.p[0], w.p[1] + 0.6, w.p[2]));
        marks.setColorAt(i, colour.set(hot ? 0xffffff : !w.inGraph ? EDIT_COLORS.rejected : w.added || w.edited ? EDIT_COLORS.edited : EDIT_COLORS.waypoint));
      });
      edits.add(marks);
    }
    if (editor.mode) {
      const shape = editor.selectedShape();
      if (shape) edits.add(new THREE.Line(lineGeometry([[shape.c[0], shape.c[1], shape.c[2]], rotateHandle(shape)]), editLook.draft));
      for (const handle of editor.handles()) {
        const hot = editor.hover?.kind === 'handle' && editor.hover.handle.kind === handle.kind && editor.hover.handle.index === handle.index;
        const cube = new THREE.Mesh(handleGeometry, hot ? editLook.hotHandle : editLook.handle);
        cube.position.set(handle.p[0], handle.p[1] + (handle.kind === 'point' ? 0.2 : 0), handle.p[2]);
        if (handle.kind === 'rotate') cube.scale.setScalar(1.4);
        cube.renderOrder = 3;
        edits.add(cube);
      }
      const d = editor.draft;
      if (d?.kind === 'box') {
        const b = d.cursor || d.a;
        const y = d.a[1];
        edits.add(new THREE.Line(lineGeometry([[d.a[0], y, d.a[2]], [b[0], y, d.a[2]], [b[0], y, b[2]], [d.a[0], y, b[2]]], true), editLook.draft));
      } else if (d?.points) {
        edits.add(new THREE.Line(lineGeometry(d.cursor ? [...d.points, d.cursor] : d.points), editLook.draft));
      }
      for (const node of edits.children) if (node.material === editLook.draft) node.renderOrder = 4;
    }
  }

  function refreshCollision() {
    const key = editor.geo ? editor.erasersKey() : '[]';
    if (key === erasersShown || editor.drag) return;
    erasersShown = key;
    const cleared = editor.clearedFlags();
    let flags = parsed.flags;
    if (cleared) {
      flags = new Uint8Array(parsed.flags);
      for (let t = 0; t < flags.length; t++) if (cleared[t]) flags[t] &= ~cleared[t];
    }
    const old = mesh;
    mesh = buildCollision(parsed, flags, sharedAttributes);
    world.remove(old);
    old.traverse((node) => {
      if (!node.isMesh) return;
      node.geometry.deleteAttribute('position');
      node.geometry.deleteAttribute('color');
      node.geometry.dispose();
      new Set(Object.values(node.userData.looks)).forEach((m) => m.dispose());
    });
    world.add(mesh);
  }

  function redrawEdits() {
    world.remove(routes);
    routes.geometry.dispose();
    routes.material.dispose();
    routes = buildRoutes(editor, scene.colors.route);
    world.add(routes);
    rebuildEdits();
    refreshCollision();
    applyLayers(false);
  }

  let press = null;
  const local = (event) => {
    const box = canvas.getBoundingClientRect();
    return [event.clientX - box.left, event.clientY - box.top];
  };
  canvas.addEventListener('pointerdown', (event) => {
    const [sx, sy] = local(event);
    press = { x: event.clientX, y: event.clientY, moved: false, editing: false, button: event.button };
    if (event.button === 0 && editor.pointerDown(editView, sx, sy, event)) {
      press.editing = true;
      canvas.setPointerCapture(event.pointerId);
      canvas.focus();
      event.stopImmediatePropagation();
    }
  }, { capture: true });
  canvas.addEventListener('pointermove', (event) => {
    const [sx, sy] = local(event);
    if (press && Math.hypot(event.clientX - press.x, event.clientY - press.y) > CLICK_SLOP) press.moved = true;
    if (press?.editing) {
      if (press.moved) editor.pointerMove(editView, sx, sy);
      event.stopImmediatePropagation();
    } else if (!press && editor.mode) editor.pointerMove(editView, sx, sy);
  }, { capture: true });
  const release = (event) => {
    if (!press) return;
    const [sx, sy] = local(event);
    const was = press;
    press = null;
    if (was.editing) { editor.pointerUp(); event.stopImmediatePropagation(); }
    if (!was.moved && was.button === 0 && event.type === 'pointerup') editor.click(editView, sx, sy, event);
  };
  canvas.addEventListener('pointerup', release, { capture: true });
  canvas.addEventListener('pointercancel', release, { capture: true });
  canvas.addEventListener('contextmenu', (event) => {
    const [sx, sy] = local(event);
    if (editor.contextMenu(editView, sx, sy)) event.preventDefault();
  });

  const replayGroup = new THREE.Group();
  world.add(replayGroup);
  const replayLook = {
    body: new THREE.CapsuleGeometry(0.35, 1.1, 4, 10),
    dot: dotTexture(),
    team: [new THREE.Color(scene.colors.alpha), new THREE.Color(scene.colors.bravo)],
  };
  const actorNodes = new Map();
  const shotGeometry = new THREE.BufferGeometry();
  const shotLines = new THREE.LineSegments(shotGeometry, new THREE.LineBasicMaterial({ vertexColors: true, transparent: true, depthTest: false, toneMapped: false }));
  shotLines.renderOrder = 6;
  shotLines.frustumCulled = false;
  replayGroup.add(shotLines);

  function disposeActor(node) {
    replayGroup.remove(node.body, node.dot, node.label);
    node.body.material.dispose();
    node.dot.material.dispose();
    node.label.material.map.dispose();
    node.label.material.dispose();
  }

  function actorNode(actor) {
    let node = actorNodes.get(actor.slot);
    if (node && node.name !== actor.name) {
      disposeActor(node);
      node = null;
    }
    if (!node) {
      const colour = replayLook.team[actor.team === 1 ? 1 : 0];
      const body = new THREE.Mesh(replayLook.body, new THREE.MeshBasicMaterial({ color: colour, toneMapped: false }));
      const dot = new THREE.Sprite(new THREE.SpriteMaterial({ map: replayLook.dot, color: colour, depthTest: false, sizeAttenuation: false, toneMapped: false }));
      const { texture, aspect } = labelTexture(actor.name);
      const label = new THREE.Sprite(new THREE.SpriteMaterial({ map: texture, depthTest: false, sizeAttenuation: false, toneMapped: false }));
      label.center.set(0, 0.5);
      dot.renderOrder = label.renderOrder = 7;
      node = { body, dot, label, name: actor.name, aspect, team: actor.team };
      actorNodes.set(actor.slot, node);
      replayGroup.add(body, dot, label);
    }
    const colour = replayLook.team[actor.team === 1 ? 1 : 0];
    node.body.material.color.copy(colour);
    node.dot.material.color.copy(colour);
    return node;
  }

  function sizeReplay() {
    if (!actorNodes.size) return;
    const perPixel = 2 / (Math.max(1, canvas.clientHeight) * camera.projectionMatrix.elements[5]);
    for (const node of actorNodes.values()) {
      const dot = node.bot ? 11 : 14;
      node.dot.scale.set(dot * perPixel, dot * perPixel, 1);
      node.label.scale.set(18 * node.aspect * perPixel, 18 * perPixel, 1);
      const distance = camera.position.distanceTo(node.dot.position);
      const right = new THREE.Vector3().setFromMatrixColumn(camera.matrixWorld, 0);
      node.label.position.copy(node.dot.position).addScaledVector(right, 11 * perPixel * distance);
    }
  }

  function setReplay(state) {
    const seen = new Set();
    for (const actor of state?.actors || []) {
      const node = actorNode(actor);
      node.bot = actor.bot;
      node.dead = actor.dead;
      seen.add(actor.slot);
      node.body.position.set(actor.x, actor.y + 0.9, actor.z);
      node.dot.position.set(actor.x, actor.y + 2.1, actor.z);
      if (actor.dead) node.dot.material.color.set(0x6b7380);
      node.dot.material.opacity = node.label.material.opacity = actor.dead ? 0.5 : 1;
      node.dot.material.transparent = node.label.material.transparent = true;
    }
    for (const [slot, node] of actorNodes) {
      const shown = seen.has(slot);
      node.body.visible = shown && !node.dead;
      node.dot.visible = node.label.visible = shown;
    }
    const shots = state?.shots || [];
    const positions = [];
    const colours = [];
    for (const shot of shots) {
      const a = Math.max(0.2, shot.alpha);
      const segment = (p, q) => {
        positions.push(p[0], p[1], p[2], q[0], q[1], q[2]);
        colours.push(1, 0.27, 0.31, a, 1, 0.27, 0.31, a);
      };
      const to = [shot.to[0], shot.to[1] + 1.2, shot.to[2]];
      if (shot.from) segment([shot.from[0], shot.from[1] + 1.5, shot.from[2]], to);
      else {
        segment([to[0] - 0.8, to[1], to[2] - 0.8], [to[0] + 0.8, to[1], to[2] + 0.8]);
        segment([to[0] - 0.8, to[1], to[2] + 0.8], [to[0] + 0.8, to[1], to[2] - 0.8]);
      }
    }
    shotGeometry.setAttribute('position', new THREE.Float32BufferAttribute(positions, 3));
    shotGeometry.setAttribute('color', new THREE.Float32BufferAttribute(colours, 4));
    shotLines.visible = positions.length > 0;
  }

  applyLayers();
  rebuildEdits();
  fit();
  renderer.setAnimationLoop(() => {
    const dt = Math.min(clock.getDelta(), 0.1);
    hazardTime.value = clock.elapsedTime;
    if (fly.on) stepFly(dt);
    else controls.update();
    skyDome.position.copy(camera.position);
    sizeReplay();
    renderer.render(world, camera);
  });

  const cutPlane = new THREE.Plane(new THREE.Vector3(0, -1, 0), 0);

  return {
    fit() {
      setNavigation('orbit');
      fit();
    },
    redraw() {
      rebuildEdits();
      applyLayers();
    },
    redrawEdits,
    setNavigation,
    setReplay,
    setCut(height) {
      if (height === null || height === undefined) {
        renderer.clippingPlanes = [];
      } else {
        cutPlane.constant = height;
        renderer.clippingPlanes = [cutPlane];
      }
      refreshShadows();
    },
    get hasArt() {
      return art !== null;
    },
    setArt(group) {
      if (art) {
        world.remove(art);
        disposeTree(art);
      }
      art = group;
      if (art) {
        art.traverse((node) => {
          if (!node.isMesh) return;
          const see = [].concat(node.material).some((m) => m.transparent);
          node.castShadow = !see;
          node.receiveShadow = true;
        });
        const [bx0, , bz0, bx1, , bz1] = scene.map.bounds;
        prepareArt(art, { playMin: [bx0, bz0], playMax: [bx1, bz1], haze: horizon })
          .then(refreshShadows);
        world.add(art);
      }
      applyLayers();
    },
    destroy() {
      renderer.setAnimationLoop(null);
      observer.disconnect();
      controls.dispose();
      for (const node of actorNodes.values()) disposeActor(node);
      replayLook.body.dispose();
      replayLook.dot.dispose();
      disposeTree(world);
      renderer.dispose();
      renderer.forceContextLoss();
      renderer.domElement.remove();
    },
  };
}
