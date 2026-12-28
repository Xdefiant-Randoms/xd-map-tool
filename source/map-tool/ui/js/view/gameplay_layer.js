import * as THREE from '../vendor/three/three.module.min.js';
import { TEAMS, VOLUME_KINDS, OBJECTIVE_KINDS } from '../core/modes.js';
import { apiBytes } from '../core/api.js';
import { parseSceneModels } from './scene_data.js';

const DEG = Math.PI / 180;
const BLOCKER_TINT = { 3: 0xe2363f, 2: 0x4ba3ff, 1: 0xf0b34a };

function labelSprite(text, colour = '#f3f5f7') {
  const canvas = document.createElement('canvas');
  const ctx = canvas.getContext('2d');
  ctx.font = '600 44px Bahnschrift, Segoe UI, sans-serif';
  const width = Math.ceil(ctx.measureText(text).width) + 32;
  canvas.width = width;
  canvas.height = 64;
  ctx.font = '600 44px Bahnschrift, Segoe UI, sans-serif';
  ctx.fillStyle = 'rgba(11,12,15,0.78)';
  ctx.fillRect(0, 0, width, 64);
  ctx.fillStyle = colour;
  ctx.textBaseline = 'middle';
  ctx.fillText(text, 16, 34);
  const texture = new THREE.CanvasTexture(canvas);
  texture.colorSpace = THREE.SRGBColorSpace;
  const sprite = new THREE.Sprite(new THREE.SpriteMaterial({ map: texture, depthTest: false, transparent: true }));
  sprite.scale.set(width / 64 * 0.6, 0.6, 1);
  sprite.renderOrder = 10;
  return sprite;
}

export function createGameplayLayer(view) {
  const { groups } = view;
  const objects = new Map();
  const modelCache = new Map();
  let highlight = null;
  let selection = null;
  let modeFilter = 0;
  let nodeProxy = null;

  const capsule = new THREE.CylinderGeometry(0.3, 0.3, 1.8, 12);
  capsule.translate(0, 0.9, 0);
  const arrow = new THREE.ConeGeometry(0.22, 0.6, 10);
  arrow.rotateZ(-Math.PI / 2);
  arrow.translate(0.55, 1.35, 0);
  const unitBox = new THREE.BoxGeometry(1, 1, 1);
  const unitEdges = new THREE.EdgesGeometry(unitBox);
  const ring = new THREE.TorusGeometry(1, 0.06, 6, 48);
  ring.rotateX(Math.PI / 2);
  const pole = new THREE.CylinderGeometry(0.05, 0.05, 2.5, 6);
  pole.translate(0, 1.25, 0);

  function key(kind, id) {
    return `${kind}:${id}`;
  }

  function clearAll() {
    for (const group of [groups.gameplay, groups.waypoints, groups.placed]) {
      for (const child of [...group.children]) {
        child.traverse((node) => {
          if (node.material?.map) node.material.map.dispose();
          if (node.isSprite || node.userData.ownsMaterial) node.material?.dispose();
          if (node.userData.ownsGeometry) node.geometry?.dispose();
        });
        group.remove(child);
      }
    }
    objects.clear();
  }

  function addSpawn(spawn, kind = 'spawn') {
    const team = TEAMS.find((t) => t.id === (spawn.team ?? 0)) ?? TEAMS[0];
    const material = new THREE.MeshStandardMaterial({ color: team.colour, roughness: 0.6, transparent: true, opacity: 0.9 });
    const group = new THREE.Group();
    const body = new THREE.Mesh(capsule, material);
    const head = new THREE.Mesh(arrow, material);
    body.userData.ownsMaterial = true;
    group.add(body, head);
    if (spawn.start) {
      const marker = new THREE.Mesh(new THREE.RingGeometry(0.45, 0.6, 24), new THREE.MeshBasicMaterial({ color: 0xffffff, side: THREE.DoubleSide }));
      marker.rotation.x = -Math.PI / 2;
      marker.position.y = 0.03;
      marker.userData.ownsGeometry = true;
      marker.userData.ownsMaterial = true;
      group.add(marker);
    }
    group.position.fromArray(spawn.p);
    group.rotation.y = (spawn.yaw ?? 0) * DEG;
    group.userData.selection = { kind, id: spawn.id };
    group.userData.modes = spawn.modes ?? 0;
    group.visible = !modeFilter || (group.userData.modes & modeFilter) !== 0;
    groups.gameplay.add(group);
    objects.set(key(kind, spawn.id), group);
  }

  function addObjective(objective) {
    const kind = OBJECTIVE_KINDS.find((k) => k.id === objective.kind);
    const group = new THREE.Group();
    const material = new THREE.MeshBasicMaterial({ color: 0xffd34d });
    const circle = new THREE.Mesh(ring, material);
    circle.scale.setScalar(objective.radius ?? kind?.radius ?? 4);
    circle.userData.ownsMaterial = true;
    group.add(circle, new THREE.Mesh(pole, material));
    const sprite = labelSprite(objective.label || kind?.label || objective.kind, '#ffd34d');
    sprite.position.y = 2.9;
    group.add(sprite);
    group.position.fromArray(objective.p);
    group.userData.selection = { kind: 'objective', id: objective.id };
    groups.gameplay.add(group);
    objects.set(key('objective', objective.id), group);
  }

  function addBox(kind, item, colour, opacity) {
    const group = new THREE.Group();
    const fill = new THREE.Mesh(unitBox, new THREE.MeshBasicMaterial({ color: colour, transparent: true, opacity, depthWrite: false }));
    const edges = new THREE.LineSegments(unitEdges, new THREE.LineBasicMaterial({ color: colour }));
    fill.userData.ownsMaterial = true;
    edges.userData.ownsMaterial = true;
    group.add(fill, edges);
    group.position.fromArray(item.p);
    group.rotation.y = (item.yaw ?? 0) * DEG;
    group.scale.fromArray(item.size ?? [1, 1, 1]);
    group.userData.selection = { kind, id: item.id };
    groups.gameplay.add(group);
    objects.set(key(kind, item.id), group);
  }

  function addWaypoints(waypoints) {
    const nodes = waypoints?.nodes ?? [];
    if (!nodes.length) return;
    const positions = new Float32Array(nodes.length * 3);
    const index = new Map();
    nodes.forEach((n, i) => {
      positions.set([n.p[0], n.p[1] + 0.15, n.p[2]], i * 3);
      index.set(n.id, i);
    });
    const pointsGeometry = new THREE.BufferGeometry();
    pointsGeometry.setAttribute('position', new THREE.BufferAttribute(positions, 3));
    const points = new THREE.Points(pointsGeometry, new THREE.PointsMaterial({ color: 0x5fd39a, size: 7, sizeAttenuation: false, depthTest: true }));
    points.userData.pickList = nodes.map((n) => ({ kind: 'node', id: n.id }));
    points.userData.ownsGeometry = true;
    points.userData.ownsMaterial = true;

    const links = waypoints.links ?? [];
    const linePositions = new Float32Array(links.length * 6);
    let used = 0;
    for (const link of links) {
      const a = index.get(link.a);
      const b = index.get(link.b);
      if (a === undefined || b === undefined) continue;
      linePositions.set(positions.subarray(a * 3, a * 3 + 3), used * 6);
      linePositions.set(positions.subarray(b * 3, b * 3 + 3), used * 6 + 3);
      used++;
    }
    const lineGeometry = new THREE.BufferGeometry();
    lineGeometry.setAttribute('position', new THREE.BufferAttribute(linePositions.subarray(0, used * 6), 3));
    const lines = new THREE.LineSegments(lineGeometry, new THREE.LineBasicMaterial({ color: 0x5fd39a, transparent: true, opacity: 0.55 }));
    lines.userData.ownsGeometry = true;
    lines.userData.ownsMaterial = true;
    groups.waypoints.add(lines, points);
  }

  function loadModel(name) {
    if (!modelCache.has(name)) {
      modelCache.set(name, apiBytes(`tool/model?name=${encodeURIComponent(name)}`)
        .then((buffer) => parseSceneModels(buffer)[0] ?? null)
        .catch(() => null));
    }
    return modelCache.get(name);
  }

  function addPlaced(item) {
    const group = new THREE.Group();
    group.position.fromArray(item.p);
    group.rotation.set((item.rot?.[0] ?? 0) * DEG, (item.rot?.[1] ?? 0) * DEG, (item.rot?.[2] ?? 0) * DEG);
    group.scale.setScalar(item.scale ?? 1);
    group.userData.selection = { kind: 'placed', id: item.id };
    groups.placed.add(group);
    objects.set(key('placed', item.id), group);
    loadModel(item.model).then((model) => {
      if (!model || group.parent !== groups.placed) return;
      group.add(view.modelObject(model));
      if (selection?.kind === 'placed' && selection.id === item.id) refreshHighlight();
    });
  }

  function refreshHighlight() {
    if (highlight) {
      highlight.removeFromParent();
      highlight.geometry.dispose();
      highlight.material.dispose();
      highlight = null;
    }
    const object = selection ? objectFor(selection) : null;
    if (object) {
      highlight = new THREE.BoxHelper(object, 0xffe066);
      highlight.material.depthTest = false;
      highlight.renderOrder = 20;
      view.scene.add(highlight);
    }
  }

  function objectFor(sel) {
    if (!sel) return null;
    if (sel.kind === 'node') return nodeProxy?.userData.selection?.id === sel.id ? nodeProxy : null;
    return objects.get(key(sel.kind, sel.id)) ?? null;
  }

  function sync(project) {
    view.detach();
    clearAll();
    if (!project) return;
    for (const spawn of project.spawns ?? []) addSpawn(spawn);
    for (const spawner of project.zombies?.spawners ?? []) {
      addSpawn({ ...spawner, team: 0, modes: 0 }, 'zspawner');
      objects.get(key('zspawner', spawner.id)).traverse((child) => { if (child.material?.color) child.material.color.setHex(0x9ce34b); });
    }
    for (const zone of project.zombies?.zones ?? []) addBox('zzone', zone, zone.active ? 0x70db8a : 0x777777, 0.08);
    for (const objective of project.objectives ?? []) addObjective(objective);
    for (const volume of project.volumes ?? []) {
      const kind = VOLUME_KINDS.find((k) => k.id === volume.kind);
      addBox('volume', volume, kind?.colour ?? 0x888888, 0.18);
    }
    for (const blocker of project.blockers ?? []) addBox('blocker', blocker, BLOCKER_TINT[blocker.flags & 3] ?? 0x888888, 0.14);
    addWaypoints(project.waypoints);
    for (const item of project.placed ?? []) addPlaced(item);
    select(selection, project);
  }

  const GIZMO = {
    spawn: { modes: ['translate', 'rotate'], yawOnly: true },
    zspawner: { modes: ['translate', 'rotate'], yawOnly: true },
    zzone: { modes: ['translate', 'rotate', 'scale'], yawOnly: true },
    objective: { modes: ['translate'] },
    volume: { modes: ['translate', 'rotate', 'scale'], yawOnly: true },
    blocker: { modes: ['translate', 'rotate', 'scale'], yawOnly: true },
    node: { modes: ['translate'] },
    placed: { modes: ['translate', 'rotate', 'scale'], uniformScale: true },
  };

  function select(sel, project) {
    selection = sel;
    if (nodeProxy) {
      nodeProxy.removeFromParent();
      nodeProxy = null;
    }
    if (sel?.kind === 'node' && project) {
      const node = project.waypoints?.nodes?.find((n) => n.id === sel.id);
      if (node) {
        nodeProxy = new THREE.Object3D();
        nodeProxy.position.fromArray(node.p);
        nodeProxy.userData.selection = sel;
        view.scene.add(nodeProxy);
      }
    }
    const object = objectFor(sel);
    if (object) view.attach(object, GIZMO[sel.kind] ?? {});
    else view.detach();
    refreshHighlight();
  }

  function setModeFilter(bits) {
    modeFilter = bits;
    for (const [k, object] of objects) {
      if (k.startsWith('spawn:')) object.visible = !bits || (object.userData.modes & bits) !== 0;
    }
  }

  function transformOf(object, kind) {
    const p = object.position.toArray().map((v) => Math.round(v * 1000) / 1000);
    const yaw = Math.round(THREE.MathUtils.radToDeg(object.rotation.y) * 10) / 10;
    const size = object.scale.toArray().map((v) => Math.max(0.1, Math.round(Math.abs(v) * 100) / 100));
    if (kind === 'placed') {
      return { p, rot: [object.rotation.x, object.rotation.y, object.rotation.z].map((r) => Math.round(THREE.MathUtils.radToDeg(r) * 10) / 10), scale: Math.round(object.scale.x * 1000) / 1000 };
    }
    return { p, yaw, size };
  }

  return { sync, select, objectFor, setModeFilter, transformOf, refreshHighlight, loadModel };
}
