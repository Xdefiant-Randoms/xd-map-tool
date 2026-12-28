import { apiBytes } from '../api.js';
import { boxBounds } from './world_geo.js';

export const MAX_FILE_BYTES = 64 * 1024;
const PICK_RADIUS = 10;
const MAX_STEP_RISE = 0.6;
const MAX_WALK_SLOPE = 1.2;
const FLAG_BULLETS = 1;
const FLAG_PLAYERS = 2;
const WALL_THICKNESS = 0.4;
const WALL_HEIGHT = 4;
const SOLID_HEIGHT = 4;
const ERASER_BELOW = 1.5;
const ERASER_HEIGHT = 6;

export const EDIT_COLORS = {
  solid: '#ff3b30',
  eraser: '#3ee6ff',
  walk: '#5fd3dc',
  edited: '#9dff6a',
  rejected: '#ff5a64',
  removed: '#8b95a3',
  waypoint: '#d6e2ee',
  selected: '#ffffff',
  draft: '#ffd24a',
};

export const TOOLS = {
  collision: [
    { id: 'select', label: 'Select', hint: 'Click a shape to select it, drag to move it, drag its corner handles to resize and the round handle to turn it. Delete removes it.' },
    { id: 'box', label: 'Box', hint: 'Click one corner, then the opposite corner. Adds a solid box standing on the ground you clicked.' },
    { id: 'wall', label: 'Wall', hint: 'Click along the wall, then double-click or press Enter to finish. Backspace removes the last point, Escape cancels.' },
    { id: 'eraser', label: 'Eraser', hint: 'Click two corners. Baked collision with its centre inside the box stops blocking (choose bullets, players or both).' },
  ],
  routes: [
    { id: 'select', label: 'Select', hint: 'Click a route or waypoint. Drag waypoints and route points (a game route becomes an edited one). Alt-click a selected route to add a point, right-click a point to delete it. Delete removes the selection.' },
    { id: 'route', label: 'Draw route', hint: 'Click a waypoint (or anywhere, for a new one), click the path, then click a waypoint to finish, or double-click / Enter to end at a new one. Backspace, Escape.' },
  ],
};

function uidBytes(hex, out, offset) {
  for (let i = 0; i < 16; i++) out[offset + i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
}

function uidHex(bytes, offset) {
  let text = '';
  for (let i = 0; i < 16; i++) text += bytes[offset + i].toString(16).padStart(2, '0');
  return text.toUpperCase();
}

function magicOf(bytes) {
  return String.fromCharCode(bytes[0], bytes[1], bytes[2], bytes[3]);
}

export function encodeCollision(mapUid, shapes) {
  const buffer = new ArrayBuffer(28 + shapes.length * 32);
  const bytes = new Uint8Array(buffer);
  const view = new DataView(buffer);
  bytes.set([88, 68, 67, 69]);
  view.setUint32(4, 1, true);
  uidBytes(mapUid, bytes, 8);
  view.setUint32(24, shapes.length, true);
  shapes.forEach((shape, i) => {
    const at = 28 + i * 32;
    bytes[at] = shape.kind === 'eraser' ? 1 : 0;
    bytes[at + 1] = shape.flags;
    [...shape.c, ...shape.h, shape.yaw].forEach((value, k) => view.setFloat32(at + 4 + k * 4, value, true));
  });
  return buffer;
}

export function decodeCollision(buffer) {
  const bytes = new Uint8Array(buffer);
  if (!bytes.length) return [];
  const view = new DataView(buffer);
  if (bytes.length < 28 || magicOf(bytes) !== 'XDCE' || view.getUint32(4, true) !== 1) throw new Error('The saved collision edits are not a version 1 .xdedit file.');
  const count = view.getUint32(24, true);
  if (bytes.length !== 28 + count * 32) throw new Error('The saved collision edits are truncated.');
  const shapes = [];
  for (let i = 0; i < count; i++) {
    const at = 28 + i * 32;
    const f = (k) => view.getFloat32(at + 4 + k * 4, true);
    shapes.push({ kind: bytes[at] === 1 ? 'eraser' : 'solid', flags: bytes[at + 1], c: [f(0), f(1), f(2)], h: [f(3), f(4), f(5)], yaw: f(6) });
  }
  return shapes;
}

export function encodeRoutes(mapUid, edits) {
  const waypoints = [...edits.waypoints];
  const removed = [...edits.removed].map((key) => key.split('|'));
  const points = edits.routes.reduce((n, r) => n + r.p.length, 0);
  const size = 40 + waypoints.length * 28 + removed.length * 32 + edits.routes.length * 40 + points * 12;
  const buffer = new ArrayBuffer(size);
  const bytes = new Uint8Array(buffer);
  const view = new DataView(buffer);
  bytes.set([88, 68, 78, 86]);
  view.setUint32(4, 1, true);
  uidBytes(mapUid, bytes, 8);
  [waypoints.length, removed.length, edits.routes.length, points].forEach((n, i) => view.setUint32(24 + i * 4, n, true));
  let at = 40;
  const floats = (values) => { for (const v of values) { view.setFloat32(at, v, true); at += 4; } };
  for (const [uid, p] of waypoints) { uidBytes(uid, bytes, at); at += 16; floats(p); }
  for (const [s, e] of removed) { uidBytes(s, bytes, at); uidBytes(e, bytes, at + 16); at += 32; }
  for (const r of edits.routes) {
    uidBytes(r.s, bytes, at);
    uidBytes(r.e, bytes, at + 16);
    view.setUint32(at + 32, r.twoWay ? 1 : 0, true);
    view.setUint32(at + 36, r.p.length, true);
    at += 40;
  }
  for (const r of edits.routes) for (const p of r.p) floats(p);
  return buffer;
}

export function decodeRoutes(buffer) {
  const edits = { waypoints: new Map(), removed: new Set(), routes: [] };
  const bytes = new Uint8Array(buffer);
  if (!bytes.length) return edits;
  const view = new DataView(buffer);
  if (bytes.length < 40 || magicOf(bytes) !== 'XDNV' || view.getUint32(4, true) !== 1) throw new Error('The saved route edits are not a version 1 .xdnav file.');
  const [nw, nr, nroutes, npoints] = [0, 1, 2, 3].map((i) => view.getUint32(24 + i * 4, true));
  if (bytes.length !== 40 + nw * 28 + nr * 32 + nroutes * 40 + npoints * 12) throw new Error('The saved route edits are truncated.');
  let at = 40;
  const float3 = () => { const p = [0, 1, 2].map((k) => view.getFloat32(at + k * 4, true)); at += 12; return p; };
  for (let i = 0; i < nw; i++) { const uid = uidHex(bytes, at); at += 16; edits.waypoints.set(uid, float3()); }
  for (let i = 0; i < nr; i++) { edits.removed.add(`${uidHex(bytes, at)}|${uidHex(bytes, at + 16)}`); at += 32; }
  const heads = [];
  for (let i = 0; i < nroutes; i++) {
    heads.push({ s: uidHex(bytes, at), e: uidHex(bytes, at + 16), twoWay: (view.getUint32(at + 32, true) & 1) === 1, n: view.getUint32(at + 36, true) });
    at += 40;
  }
  for (const head of heads) {
    const p = [];
    for (let k = 0; k < head.n; k++) p.push(float3());
    edits.routes.push({ s: head.s, e: head.e, twoWay: head.twoWay, p });
  }
  return edits;
}

function distance2d(a, b) {
  return Math.hypot(a[0] - b[0], a[1] - b[1]);
}

function segmentDistance(p, a, b) {
  const dx = b[0] - a[0], dy = b[1] - a[1];
  const length = dx * dx + dy * dy;
  const t = length > 1e-9 ? Math.max(0, Math.min(1, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length)) : 0;
  return { d: Math.hypot(a[0] + dx * t - p[0], a[1] + dy * t - p[1]), t };
}

function insidePolygon(p, polygon) {
  let inside = false;
  for (let i = 0, j = polygon.length - 1; i < polygon.length; j = i++) {
    const [xi, yi] = polygon[i], [xj, yj] = polygon[j];
    if ((yi > p[1]) !== (yj > p[1]) && p[0] < ((xj - xi) * (p[1] - yi)) / (yj - yi) + xi) inside = !inside;
  }
  return inside;
}

export function footprint(shape) {
  const c = Math.cos(shape.yaw), s = Math.sin(shape.yaw);
  return [[-1, -1], [1, -1], [1, 1], [-1, 1]].map(([i, k]) => {
    const x = i * shape.h[0], z = k * shape.h[2];
    return [shape.c[0] + x * c + z * s, shape.c[1], shape.c[2] - x * s + z * c];
  });
}

export function rotateHandle(shape) {
  const reach = shape.h[0] + Math.max(1, shape.h[0] * 0.25);
  return [shape.c[0] + reach * Math.cos(shape.yaw), shape.c[1], shape.c[2] - reach * Math.sin(shape.yaw)];
}

function classify(sp, points, ep, special) {
  if (!points.length || special) return 'special';
  let previous = sp;
  for (const next of [...points, ep]) {
    const rise = Math.abs(next[1] - previous[1]);
    const run = Math.hypot(next[0] - previous[0], next[2] - previous[2]);
    if (rise > MAX_STEP_RISE && rise > MAX_WALK_SLOPE * run) return 'steep';
    previous = next;
  }
  return 'walk';
}

function largestComponent(count, arcs) {
  const forward = Array.from({ length: count }, () => []), backward = Array.from({ length: count }, () => []);
  for (const [a, b] of arcs) { forward[a].push(b); backward[b].push(a); }
  const order = [], seen = new Uint8Array(count);
  for (let root = 0; root < count; root++) {
    if (seen[root]) continue;
    const stack = [[root, 0]];
    seen[root] = 1;
    while (stack.length) {
      const top = stack[stack.length - 1];
      if (top[1] < forward[top[0]].length) {
        const to = forward[top[0]][top[1]++];
        if (!seen[to]) { seen[to] = 1; stack.push([to, 0]); }
        continue;
      }
      order.push(top[0]);
      stack.pop();
    }
  }
  const component = new Int32Array(count).fill(-1);
  const sizes = [];
  for (let i = order.length - 1; i >= 0; i--) {
    if (component[order[i]] >= 0) continue;
    const id = sizes.length;
    sizes.push(0);
    const stack = [order[i]];
    component[order[i]] = id;
    while (stack.length) {
      const at = stack.pop();
      sizes[id]++;
      for (const from of backward[at]) if (component[from] < 0) { component[from] = id; stack.push(from); }
    }
  }
  if (!sizes.length) return new Set();
  const best = sizes.indexOf(Math.max(...sizes));
  const members = new Set();
  for (let i = 0; i < count; i++) if (component[i] === best) members.add(i);
  return members;
}

function newWaypointUid() {
  const random = new Uint8Array(12);
  crypto.getRandomValues(random);
  return `45444954${[...random].map((b) => b.toString(16).padStart(2, '0')).join('')}`.toUpperCase();
}

const READS = { collision: ['collision', 'routes'], routes: ['routes'], viewer: ['collision', 'routes'] };

export function createEditor({ map, overlays, frameHeight = 0, mode = null, onChange = () => {} }) {
  const compiled = overlays.routes.map((r) => {
    const p = [];
    for (let i = 0; i < r.p.length; i += 3) p.push([r.p[i], r.p[i + 1], r.p[i + 2]]);
    return { s: r.s, e: r.e, sp: r.sp, ep: r.ep, special: Boolean(r.special), navmesh: r.navmesh, p };
  });
  const compiledPairs = new Set(compiled.map((r) => `${r.s}|${r.e}`));
  let state = { shapes: [], waypoints: new Map(), removed: new Set(), routes: [] };
  let saved = { collision: '', routes: '' };
  let undoStack = [], redoStack = [];
  let nextId = 1;
  let derived = null;

  const editor = {
    mode: null,
    tool: 'select',
    selection: null,
    hover: null,
    draft: null,
    drag: null,
    geo: null,
    status: '',
    get state() { return state; },
    get derived() { return derived; },
  };

  const withIds = (list) => list.map((item) => ({ ...item, id: nextId++ }));
  const collisionKey = () => JSON.stringify(state.shapes.map(({ id, ...shape }) => shape));
  const routesKey = () => JSON.stringify([[...state.waypoints].sort(), [...state.removed].sort(), state.routes.map(({ id, ...r }) => r)]);

  function snapshot() {
    return { shapes: structuredClone(state.shapes), waypoints: new Map([...state.waypoints].map(([k, v]) => [k, [...v]])), removed: new Set(state.removed), routes: structuredClone(state.routes) };
  }

  function changed() {
    derive();
    onChange();
  }

  function edit(fn) {
    undoStack.push(snapshot());
    if (undoStack.length > 200) undoStack.shift();
    redoStack = [];
    fn(state);
    changed();
  }

  function derive() {
    const positions = new Map();
    for (const r of compiled) {
      if (!positions.has(r.s)) positions.set(r.s, r.sp);
      if (!positions.has(r.e)) positions.set(r.e, r.ep);
    }
    const compiledWaypoints = new Set(positions.keys());
    for (const [uid, p] of state.waypoints) positions.set(uid, p);
    const routes = [];
    const removed = [];
    compiled.forEach((r, index) => {
      const item = { key: `c${index}`, source: 'compiled', id: index, s: r.s, e: r.e, p: r.p, navmesh: r.navmesh, special: r.special };
      if (state.removed.has(`${r.s}|${r.e}`)) removed.push(item);
      else routes.push(item);
    });
    let unresolved = 0;
    for (const r of state.routes) {
      if (!positions.has(r.s) || !positions.has(r.e)) { unresolved++; continue; }
      routes.push({ key: `e${r.id}`, source: 'edited', id: r.id, s: r.s, e: r.e, p: r.p, navmesh: true, special: false, twoWay: r.twoWay });
    }
    const nodeIndex = new Map();
    const node = (uid) => { if (!nodeIndex.has(uid)) nodeIndex.set(uid, nodeIndex.size); return nodeIndex.get(uid); };
    const arcs = [];
    for (const item of routes) {
      const directions = item.twoWay ? [[item.s, item.e, item.p], [item.e, item.s, [...item.p].reverse()]] : [[item.s, item.e, item.p]];
      item.status = 'walk';
      for (const [s, e, p] of directions) {
        const from = node(s), to = node(e);
        const status = classify(positions.get(s), p, positions.get(e), item.special);
        if (status !== 'walk') item.status = status;
        else if (from !== to) arcs.push([from, to, item]);
      }
    }
    const members = largestComponent(nodeIndex.size, arcs);
    for (const item of routes) {
      if (item.status === 'walk' && !(members.has(nodeIndex.get(item.s)) && members.has(nodeIndex.get(item.e)))) item.status = 'outside';
    }
    const used = new Map();
    for (const item of routes) for (const uid of [item.s, item.e]) used.set(uid, (used.get(uid) || 0) + 1);
    const waypoints = [...positions].map(([uid, p]) => ({
      uid, p, edited: state.waypoints.has(uid), added: !compiledWaypoints.has(uid), used: used.get(uid) || 0,
      inGraph: members.has(nodeIndex.get(uid)),
    }));
    const count = (status) => routes.filter((r) => r.status === status).length;
    derived = {
      routes, removed, waypoints, positions,
      stats: {
        nodes: members.size, walk: count('walk'), steep: count('steep'), special: count('special'), outside: count('outside'),
        edited: state.routes.length, removed: state.removed.size, unresolved, shapes: state.shapes.length,
      },
    };
  }

  editor.load = async () => {
    const reads = READS[mode ?? 'viewer'];
    const fetchFile = (name) => (reads.includes(name) ? apiBytes(`/api/admin/world/${name}/edits?map=${map.uid}`) : new ArrayBuffer(0));
    try {
      const [collisionBytes, routeBytes] = await Promise.all([fetchFile('collision'), fetchFile('routes')]);
      const routes = decodeRoutes(routeBytes);
      state = { shapes: withIds(decodeCollision(collisionBytes)), waypoints: routes.waypoints, removed: routes.removed, routes: withIds(routes.routes) };
      saved = { collision: collisionKey(), routes: routesKey() };
      undoStack = [];
      redoStack = [];
      editor.selection = editor.draft = editor.hover = null;
      editor.status = '';
      changed();
    } catch (error) {
      editor.status = `Saved edits could not be read (${error.message}), so editing is off to keep them safe. Reload the page to try again.`;
      throw error;
    }
    editor.mode = mode;
    editor.tool = 'select';
  };

  editor.dirty = () => (mode === 'collision' ? collisionKey() !== saved.collision : mode === 'routes' && routesKey() !== saved.routes);

  editor.size = () => (mode === 'collision' ? encodeCollision(map.uid, state.shapes).byteLength : mode === 'routes' ? encodeRoutes(map.uid, state).byteLength : 0);

  editor.save = async () => {
    if (!editor.dirty()) return {};
    if (editor.size() > MAX_FILE_BYTES) {
      throw new Error('The edits are larger than the 64 KiB the server accepts in one save. Remove some shapes or route points.');
    }
    const results = {};
    if (mode === 'collision') {
      results.collision = await apiBytes(`/api/admin/world/collision/edits?map=${map.uid}`, state.shapes.length ? encodeCollision(map.uid, state.shapes) : new ArrayBuffer(0));
      saved.collision = collisionKey();
    } else {
      const empty = !state.waypoints.size && !state.removed.size && !state.routes.length;
      results.routes = await apiBytes(`/api/admin/world/routes/edits?map=${map.uid}`, empty ? new ArrayBuffer(0) : encodeRoutes(map.uid, state));
      saved.routes = routesKey();
    }
    onChange();
    return results;
  };

  editor.undo = () => {
    if (!undoStack.length) return;
    redoStack.push(snapshot());
    state = undoStack.pop();
    editor.selection = editor.draft = null;
    changed();
  };

  editor.redo = () => {
    if (!redoStack.length) return;
    undoStack.push(snapshot());
    state = redoStack.pop();
    editor.selection = editor.draft = null;
    changed();
  };

  editor.canUndo = () => undoStack.length > 0;
  editor.canRedo = () => redoStack.length > 0;

  editor.setTool = (tool) => {
    editor.tool = tool;
    editor.draft = editor.drag = null;
    onChange();
  };

  const shapeById = (id) => state.shapes.find((s) => s.id === id);
  const routeById = (id) => state.routes.find((r) => r.id === id);
  editor.selectedShape = () => (editor.selection?.kind === 'shape' ? shapeById(editor.selection.id) : null);
  editor.selectedRoute = () => {
    const sel = editor.selection;
    if (sel?.kind === 'route') return derived.routes.find((r) => r.source === 'edited' && r.id === sel.id) || null;
    if (sel?.kind === 'compiled') return derived.routes.find((r) => r.source === 'compiled' && r.id === sel.id) || null;
    return null;
  };
  editor.selectedWaypoint = () => (editor.selection?.kind === 'waypoint' ? derived.waypoints.find((w) => w.uid === editor.selection.id) || null : null);

  editor.handles = () => {
    const shape = editor.selectedShape();
    if (shape) return [...footprint(shape).map((p, index) => ({ kind: 'resize', index, p })), { kind: 'rotate', index: 0, p: rotateHandle(shape) }];
    const route = editor.selectedRoute();
    if (route) return route.p.map((p, index) => ({ kind: 'point', index, p }));
    return [];
  };

  function pick(view, sx, sy) {
    const at = [sx, sy];
    const near = (p) => { const q = view.project(p[0], p[1], p[2]); return q ? distance2d(q, at) : Infinity; };
    let best = null, bestD = PICK_RADIUS;
    for (const handle of editor.handles()) {
      const d = near(handle.p);
      if (d < bestD) { bestD = d; best = { kind: 'handle', handle }; }
    }
    if (best) return best;
    if (editor.mode === 'routes') {
      for (const w of derived.waypoints) {
        const d = near(w.p);
        if (d < bestD) { bestD = d; best = { kind: 'waypoint', id: w.uid }; }
      }
      if (best) return best;
      for (const r of derived.routes) {
        const screen = r.p.map((p) => view.project(p[0], p[1], p[2]));
        for (let i = 1; i < screen.length; i++) {
          if (!screen[i - 1] || !screen[i]) continue;
          const { d } = segmentDistance(at, screen[i - 1], screen[i]);
          if (d < bestD) { bestD = d; best = { kind: r.source === 'edited' ? 'route' : 'compiled', id: r.id, segment: i }; }
        }
      }
      return best;
    }
    if (editor.mode === 'collision') {
      for (let i = state.shapes.length - 1; i >= 0; i--) {
        const polygon = footprint(state.shapes[i]).map((p) => view.project(p[0], p[1], p[2]));
        if (polygon.every(Boolean) && insidePolygon(at, polygon)) return { kind: 'shape', id: state.shapes[i].id };
      }
    }
    return null;
  }

  function ground(view, sx, sy, refY) {
    return view.groundAt(sx, sy, refY ?? frameHeight);
  }

  function referenceHeight(view, sx, sy) {
    const d = editor.draft;
    if (d?.points?.length) return d.points[d.points.length - 1][1];
    if (d?.a) return d.a[1];
    const at = view.planeAt(sx, sy, frameHeight);
    let best = frameHeight, bestD = 40;
    if (at) {
      for (const w of derived.waypoints) {
        const dist = Math.hypot(w.p[0] - at[0], w.p[2] - at[2]);
        if (dist < bestD) { bestD = dist; best = w.p[1]; }
      }
    }
    return best;
  }

  function addShape(shape) {
    const id = nextId++;
    edit((s) => s.shapes.push({ ...shape, id }));
    editor.selection = { kind: 'shape', id };
    changed();
  }

  function boxFromCorners(kind, a, b) {
    const base = Math.min(a[1], b[1]);
    const solid = kind === 'solid';
    const height = solid ? SOLID_HEIGHT : ERASER_HEIGHT;
    return {
      kind, flags: FLAG_BULLETS | FLAG_PLAYERS, yaw: 0,
      c: [(a[0] + b[0]) / 2, (solid ? base : base - ERASER_BELOW) + height / 2, (a[2] + b[2]) / 2],
      h: [Math.max(0.1, Math.abs(a[0] - b[0]) / 2), height / 2, Math.max(0.1, Math.abs(a[2] - b[2]) / 2)],
    };
  }

  function finishWall() {
    const points = editor.draft?.points || [];
    editor.draft = null;
    const boxes = [];
    for (let i = 1; i < points.length; i++) {
      const [a, b] = [points[i - 1], points[i]];
      const dx = b[0] - a[0], dz = b[2] - a[2];
      const length = Math.hypot(dx, dz);
      if (length < 0.05) continue;
      const base = Math.min(a[1], b[1]);
      boxes.push({ kind: 'solid', flags: FLAG_BULLETS | FLAG_PLAYERS, yaw: Math.atan2(-dz, dx),
        c: [(a[0] + b[0]) / 2, base + WALL_HEIGHT / 2, (a[2] + b[2]) / 2], h: [length / 2 + WALL_THICKNESS / 2, WALL_HEIGHT / 2, WALL_THICKNESS / 2] });
    }
    if (!boxes.length) { changed(); return; }
    const ids = boxes.map(() => nextId++);
    edit((s) => boxes.forEach((box, i) => s.shapes.push({ ...box, id: ids[i] })));
    editor.selection = { kind: 'shape', id: ids[ids.length - 1] };
    changed();
  }

  function finishRoute(endUid) {
    const draft = editor.draft;
    editor.draft = null;
    if (!draft || draft.points.length < 2) { changed(); return; }
    const points = draft.points.map((p) => [...p]);
    const startUid = draft.start || newWaypointUid();
    const end = endUid || newWaypointUid();
    if (startUid === end) { editor.status = 'A route needs two different waypoints.'; changed(); return; }
    const id = nextId++;
    edit((s) => {
      if (!draft.start) s.waypoints.set(startUid, points[0]);
      if (!endUid) s.waypoints.set(end, points[points.length - 1]);
      s.routes.push({ id, s: startUid, e: end, twoWay: true, p: points });
    });
    editor.selection = { kind: 'route', id };
    changed();
  }

  function convertCompiled(index) {
    const r = compiled[index];
    const reverse = compiledPairs.has(`${r.e}|${r.s}`);
    const id = nextId++;
    edit((s) => {
      s.removed.add(`${r.s}|${r.e}`);
      if (reverse) s.removed.add(`${r.e}|${r.s}`);
      s.routes.push({ id, s: r.s, e: r.e, twoWay: reverse, p: r.p.map((p) => [...p]) });
    });
    editor.selection = { kind: 'route', id };
    return routeById(id);
  }

  function moveWaypoint(uid, p) {
    const old = derived.positions.get(uid);
    state.waypoints.set(uid, p);
    for (const r of state.routes) {
      if (r.s === uid && old && distance2d([r.p[0][0], r.p[0][2]], [old[0], old[2]]) < 0.01) r.p[0] = [...p];
      const last = r.p.length - 1;
      if (r.e === uid && old && distance2d([r.p[last][0], r.p[last][2]], [old[0], old[2]]) < 0.01) r.p[last] = [...p];
    }
  }

  editor.deleteSelection = () => {
    const sel = editor.selection;
    if (!sel) return;
    if (sel.kind === 'shape') edit((s) => { s.shapes = s.shapes.filter((x) => x.id !== sel.id); });
    else if (sel.kind === 'route') edit((s) => { s.routes = s.routes.filter((r) => r.id !== sel.id); });
    else if (sel.kind === 'compiled') {
      const r = compiled[sel.id];
      edit((s) => {
        s.removed.add(`${r.s}|${r.e}`);
        if (compiledPairs.has(`${r.e}|${r.s}`)) s.removed.add(`${r.e}|${r.s}`);
      });
    } else if (sel.kind === 'waypoint') {
      const w = editor.selectedWaypoint();
      if (!w || (w.added && w.used)) { editor.status = 'Delete the routes using this waypoint first.'; onChange(); return; }
      edit((s) => { s.waypoints.delete(sel.id); });
    }
    editor.selection = null;
    changed();
  };

  editor.updateShape = (id, patch) => edit((s) => { Object.assign(s.shapes.find((x) => x.id === id), patch); });
  editor.updateRoute = (id, patch) => edit((s) => { Object.assign(s.routes.find((x) => x.id === id), patch); });
  editor.reverseRoute = (id) => edit((s) => {
    const r = s.routes.find((x) => x.id === id);
    [r.s, r.e] = [r.e, r.s];
    r.p.reverse();
  });
  editor.restoreAllRemoved = () => edit((s) => { s.removed.clear(); });
  editor.restoreCompiled = (index) => {
    const r = compiled[index];
    edit((s) => { s.removed.delete(`${r.s}|${r.e}`); s.removed.delete(`${r.e}|${r.s}`); });
  };

  editor.pointerDown = (view, sx, sy, event) => {
    if (!editor.mode || editor.tool !== 'select' || event.button !== 0) return false;
    const hit = pick(view, sx, sy);
    if (!hit) return false;
    if (hit.kind === 'handle') {
      const shape = editor.selectedShape();
      if (shape) {
        editor.drag = { kind: hit.handle.kind, index: hit.handle.index, id: shape.id, undo: snapshot(), fixed: footprint(shape)[(hit.handle.index + 2) % 4] };
        return true;
      }
      const route = editor.selectedRoute();
      if (route) {
        editor.drag = { kind: 'point', index: hit.handle.index, source: route.source, id: route.id, undo: snapshot() };
        return true;
      }
      return false;
    }
    if (hit.kind === 'shape') {
      editor.selection = { kind: 'shape', id: hit.id };
      const shape = shapeById(hit.id);
      const grab = view.planeAt(sx, sy, shape.c[1]);
      editor.drag = { kind: 'move', id: hit.id, undo: snapshot(), offset: grab ? [shape.c[0] - grab[0], shape.c[2] - grab[2]] : [0, 0] };
      changed();
      return true;
    }
    if (hit.kind === 'waypoint') {
      editor.selection = { kind: 'waypoint', id: hit.id };
      editor.drag = { kind: 'waypoint', id: hit.id, undo: snapshot() };
      changed();
      return true;
    }
    return false;
  };

  editor.pointerMove = (view, sx, sy) => {
    const drag = editor.drag;
    if (drag) {
      if (!drag.moved) {
        drag.moved = true;
        undoStack.push(drag.undo);
        redoStack = [];
        if (drag.kind === 'point' && drag.source === 'compiled') {
          undoStack.pop();
          const route = convertCompiled(drag.id);
          drag.source = 'edited';
          drag.id = route.id;
        }
      }
      dragTo(view, sx, sy, drag);
      changed();
      return;
    }
    const hover = editor.mode ? pick(view, sx, sy) : null;
    const cursor = editor.draft && editor.mode ? (editor.draft.kind === 'box' ? view.planeAt(sx, sy, editor.draft.a[1]) : ground(view, sx, sy, referenceHeight(view, sx, sy))) : null;
    if (editor.draft) editor.draft.cursor = cursor;
    if (JSON.stringify(hover) !== JSON.stringify(editor.hover) || editor.draft) {
      editor.hover = hover;
      onChange('hover');
    }
  };

  function dragTo(view, sx, sy, drag) {
    if (drag.kind === 'move') {
      const shape = shapeById(drag.id);
      const p = view.planeAt(sx, sy, shape.c[1]);
      if (p) { shape.c[0] = p[0] + drag.offset[0]; shape.c[2] = p[2] + drag.offset[1]; }
    } else if (drag.kind === 'resize') {
      const shape = shapeById(drag.id);
      const p = view.planeAt(sx, sy, shape.c[1]);
      if (!p) return;
      const c = Math.cos(shape.yaw), s = Math.sin(shape.yaw);
      const dx = p[0] - drag.fixed[0], dz = p[2] - drag.fixed[2];
      const lx = dx * c - dz * s, lz = dx * s + dz * c;
      shape.h[0] = Math.max(0.05, Math.abs(lx) / 2);
      shape.h[2] = Math.max(0.05, Math.abs(lz) / 2);
      shape.c[0] = drag.fixed[0] + (lx / 2) * c + (lz / 2) * s;
      shape.c[2] = drag.fixed[2] - (lx / 2) * s + (lz / 2) * c;
    } else if (drag.kind === 'rotate') {
      const shape = shapeById(drag.id);
      const p = view.planeAt(sx, sy, shape.c[1]);
      if (p) shape.yaw = Math.atan2(-(p[2] - shape.c[2]), p[0] - shape.c[0]);
    } else if (drag.kind === 'point') {
      const route = routeById(drag.id);
      const old = route.p[drag.index];
      const p = ground(view, sx, sy, old[1]);
      if (p) route.p[drag.index] = p;
    } else if (drag.kind === 'waypoint') {
      const old = derived.positions.get(drag.id);
      const p = ground(view, sx, sy, old?.[1]);
      if (p) moveWaypoint(drag.id, p);
    }
  }

  editor.pointerUp = () => {
    const drag = editor.drag;
    editor.drag = null;
    if (drag?.moved) changed();
  };

  editor.click = (view, sx, sy, event) => {
    if (!editor.mode) return;
    editor.status = '';
    const tool = editor.tool;
    if (tool === 'select') {
      const hit = pick(view, sx, sy);
      if (hit?.kind === 'handle') return;
      if ((hit?.kind === 'route') && event.altKey && editor.selection?.kind === 'route' && editor.selection.id === hit.id) {
        const p = ground(view, sx, sy, routeById(hit.id).p[hit.segment][1]);
        if (p) edit((s) => { s.routes.find((r) => r.id === hit.id).p.splice(hit.segment, 0, p); });
        return;
      }
      editor.selection = hit && hit.kind !== 'handle' ? { kind: hit.kind, id: hit.id } : null;
      changed();
      return;
    }
    if (tool === 'box' || tool === 'eraser') {
      const draft = editor.draft;
      if (!draft) {
        const a = ground(view, sx, sy, referenceHeight(view, sx, sy));
        if (a) editor.draft = { kind: 'box', a, cursor: a };
        changed();
        return;
      }
      const b = view.planeAt(sx, sy, draft.a[1]);
      editor.draft = null;
      if (b && Math.abs(b[0] - draft.a[0]) > 0.05 && Math.abs(b[2] - draft.a[2]) > 0.05) addShape(boxFromCorners(tool === 'box' ? 'solid' : 'eraser', draft.a, b));
      else changed();
      return;
    }
    if (tool === 'wall') {
      const p = ground(view, sx, sy, referenceHeight(view, sx, sy));
      if (!p) return;
      const draft = editor.draft || (editor.draft = { kind: 'wall', points: [] });
      const last = draft.points[draft.points.length - 1];
      if (!last || Math.hypot(p[0] - last[0], p[2] - last[2]) > 0.05) draft.points.push(p);
      changed();
      return;
    }
    if (tool === 'route') {
      const hit = pick(view, sx, sy);
      const waypoint = hit?.kind === 'waypoint' ? derived.waypoints.find((w) => w.uid === hit.id) : null;
      const draft = editor.draft;
      if (!draft) {
        const p = waypoint ? [...waypoint.p] : ground(view, sx, sy, referenceHeight(view, sx, sy));
        if (p) editor.draft = { kind: 'route', start: waypoint?.uid || null, points: [p], cursor: p };
        changed();
        return;
      }
      if (waypoint && waypoint.uid !== draft.start) {
        draft.points.push([...waypoint.p]);
        finishRoute(waypoint.uid);
        return;
      }
      const p = ground(view, sx, sy, referenceHeight(view, sx, sy));
      const last = draft.points[draft.points.length - 1];
      if (p && Math.hypot(p[0] - last[0], p[2] - last[2]) > 0.05) draft.points.push(p);
      changed();
    }
  };

  editor.doubleClick = () => {
    if (editor.draft?.kind === 'wall') { finishWall(); return true; }
    if (editor.draft?.kind === 'route') { finishRoute(null); return true; }
    return Boolean(editor.mode && editor.tool !== 'select');
  };

  editor.contextMenu = (view, sx, sy) => {
    if (!editor.mode) return false;
    const hit = pick(view, sx, sy);
    if (hit?.kind !== 'handle' || hit.handle.kind !== 'point') return false;
    const route = editor.selectedRoute();
    if (!route || route.p.length <= 2) return true;
    let id = route.id;
    if (route.source === 'compiled') id = convertCompiled(route.id).id;
    edit((s) => { s.routes.find((r) => r.id === id).p.splice(hit.handle.index, 1); });
    return true;
  };

  editor.key = (event) => {
    if (!editor.mode) return false;
    const ctrl = event.ctrlKey || event.metaKey;
    if (ctrl && event.code === 'KeyZ') { if (event.shiftKey) editor.redo(); else editor.undo(); return true; }
    if (ctrl && event.code === 'KeyY') { editor.redo(); return true; }
    if (event.key === 'Escape') {
      if (editor.draft) editor.draft = null;
      else editor.selection = null;
      changed();
      return true;
    }
    if (event.key === 'Enter' && editor.draft) { editor.doubleClick(); return true; }
    if (event.key === 'Backspace' && editor.draft?.points) {
      editor.draft.points.pop();
      if (!editor.draft.points.length) editor.draft = null;
      changed();
      return true;
    }
    if ((event.key === 'Delete' || event.key === 'Backspace') && editor.selection) { editor.deleteSelection(); return true; }
    return false;
  };

  editor.clearedFlags = () => {
    const erasers = state.shapes.filter((s) => s.kind === 'eraser');
    if (!erasers.length || !editor.geo) return null;
    const cleared = new Uint8Array(editor.geo.triangleCount);
    for (const shape of erasers) for (const t of editor.geo.trianglesInBox(shape)) cleared[t] |= shape.flags;
    return cleared;
  };

  editor.erasersKey = () => JSON.stringify(state.shapes.filter((s) => s.kind === 'eraser').map(({ c, h, yaw, flags }) => [c, h, yaw, flags]));

  editor.boundsOf = (shape) => boxBounds(shape);

  derive();
  return editor;
}
