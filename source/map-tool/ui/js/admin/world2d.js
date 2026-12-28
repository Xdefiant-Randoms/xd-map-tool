import { EDIT_COLORS, footprint, rotateHandle } from './world_edit.js';

const HIT_RADIUS = 9;
const MIN_SCALE = 0.15;
const MAX_SCALE = 90;
const CLICK_SLOP = 4;

function stripePattern(g, colour, dark, size = 18) {
  const tile = document.createElement('canvas');
  tile.width = tile.height = size;
  const t = tile.getContext('2d');
  t.fillStyle = dark;
  t.fillRect(0, 0, size, size);
  t.fillStyle = colour;
  for (const shift of [-size, 0, size]) {
    t.beginPath();
    t.moveTo(shift, size);
    t.lineTo(shift + size / 2, size);
    t.lineTo(shift + size, 0);
    t.lineTo(shift + size / 2, 0);
    t.closePath();
    t.fill();
  }
  return g.createPattern(tile, 'repeat');
}

export function createMap2d(host, scene) {
  const canvas = document.createElement('canvas');
  canvas.setAttribute('aria-label', `Top-down map of ${scene.map.name}`);
  host.append(canvas);
  const g = canvas.getContext('2d');
  const view = { cx: 0, cz: 0, scale: 1 };
  const editor = scene.editor;
  let width = 0;
  let height = 0;
  let pending = 0;
  let atlas = null;
  let hover = null;
  let drag = null;
  let press = null;
  const hazard = { solid: stripePattern(g, 'rgba(255, 59, 48, .62)', 'rgba(40, 0, 0, .28)'), eraser: stripePattern(g, 'rgba(62, 230, 255, .42)', 'rgba(0, 30, 40, .18)', 12) };

  if (scene.map.atlas && scene.map.bounds) {
    const image = new Image();
    image.onload = () => { atlas = image; requestDraw(); };
    image.src = `/assets/atlas/${scene.map.uid}.webp`;
  }

  const toScreen = (x, z) => [(x - view.cx) * view.scale + width / 2, (view.cz - z) * view.scale + height / 2];
  const toWorld = (sx, sy) => [(sx - width / 2) / view.scale + view.cx, view.cz - (sy - height / 2) / view.scale];

  const editView = {
    project: (x, y, z) => toScreen(x, z),
    planeAt: (sx, sy, y) => { const [x, z] = toWorld(sx, sy); return [x, y, z]; },
    groundAt: (sx, sy, near) => {
      const [x, z] = toWorld(sx, sy);
      const y = editor?.geo?.heightAt(x, z, near);
      return [x, y ?? near, z];
    },
  };

  function fit() {
    const [x0, z0, x1, z1] = scene.frame;
    view.cx = (x0 + x1) / 2;
    view.cz = (z0 + z1) / 2;
    view.scale = Math.min(MAX_SCALE, Math.max(MIN_SCALE, Math.min(width / (x1 - x0 || 1), height / (z1 - z0 || 1)) * 0.92));
    requestDraw();
  }

  function requestDraw() {
    if (!pending) pending = requestAnimationFrame(draw);
  }

  function drawAtlas() {
    const [x0, , z0, x1, , z1] = scene.map.bounds;
    const [sx0, sy0] = toScreen(x0, z1);
    const [sx1, sy1] = toScreen(x1, z0);
    g.imageSmoothingEnabled = view.scale < 10;
    g.drawImage(atlas, sx0, sy0, sx1 - sx0, sy1 - sy0);
  }

  function drawGrid() {
    const step = view.scale > 2 ? 10 : view.scale > 0.4 ? 50 : 100;
    const [wx0, wz1] = toWorld(0, 0);
    const [wx1, wz0] = toWorld(width, height);
    g.strokeStyle = 'rgba(203, 213, 222, .09)';
    g.lineWidth = 1;
    g.beginPath();
    for (let x = Math.ceil(wx0 / step) * step; x <= wx1; x += step) {
      const [sx] = toScreen(x, 0);
      g.moveTo(Math.round(sx) + 0.5, 0);
      g.lineTo(Math.round(sx) + 0.5, height);
    }
    for (let z = Math.ceil(wz0 / step) * step; z <= wz1; z += step) {
      const [, sy] = toScreen(0, z);
      g.moveTo(0, Math.round(sy) + 0.5);
      g.lineTo(width, Math.round(sy) + 0.5);
    }
    g.stroke();
  }

  function drawVolumes() {
    const { layers, colors } = scene;
    for (const v of scene.overlays.volumes) {
      const water = v.kind === 'water' || v.kind === 'deep_water';
      if ((v.kind === 'kill' && !layers.kill) || (water && !layers.water) || (v.kind === 'boundary' && !layers.boundary)) continue;
      const corners = [[1, 1], [1, -1], [-1, -1], [-1, 1]].map(([i, k]) => toScreen(
        v.c[0] + v.ax[0] * v.h[0] * i + v.az[0] * v.h[2] * k,
        v.c[2] + v.ax[2] * v.h[0] * i + v.az[2] * v.h[2] * k));
      g.beginPath();
      corners.forEach(([sx, sy], n) => (n ? g.lineTo(sx, sy) : g.moveTo(sx, sy)));
      g.closePath();
      const style = colors.volume[v.kind] || colors.volume.kill;
      g.setLineDash(v.kind === 'boundary' ? [8, 6] : []);
      g.lineWidth = v.kind === 'boundary' ? 2 : 1.25;
      if (style.fill) { g.fillStyle = style.fill; g.fill(); }
      g.strokeStyle = style.stroke;
      g.stroke();
    }
    g.setLineDash([]);
  }

  function routeColour(route) {
    if (route.status === 'special') return 'rgba(95, 211, 220, .35)';
    if (route.status !== 'walk') return EDIT_COLORS.rejected;
    return route.source === 'edited' ? EDIT_COLORS.edited : scene.colors.route;
  }

  function isSelected(route) {
    const sel = editor?.selection;
    return Boolean(sel && ((sel.kind === 'route' && route.source === 'edited') || (sel.kind === 'compiled' && route.source === 'compiled')) && sel.id === route.id);
  }

  function isHovered(route) {
    const h = editor?.hover;
    if (h && ((h.kind === 'route' && route.source === 'edited') || (h.kind === 'compiled' && route.source === 'compiled')) && h.id === route.id) return true;
    return hover?.kind === 'route' && editor?.derived.routes[hover.index] === route;
  }

  function drawRoutes() {
    const { routes, removed } = editor.derived;
    const dots = view.scale > 5;
    const routesMode = editor.mode === 'routes';
    if (routesMode) for (const route of removed) strokeRoute(route.p, 'rgba(139, 149, 163, .45)', 1, false, [2, 4]);
    let top = [];
    for (const route of routes) {
      if (isSelected(route) || isHovered(route)) { top.push(route); continue; }
      const dash = route.status === 'walk' ? (route.navmesh ? [] : [5, 4]) : [6, 4];
      strokeRoute(route.p, routeColour(route), route.source === 'edited' ? 2 : 1.5, dots, dash);
    }
    for (const route of top) strokeRoute(route.p, '#ffffff', isSelected(route) ? 3 : 2.5, true, []);
    if (routesMode) drawWaypoints();
  }

  function strokeRoute(points, color, lineWidth, dots, dash) {
    g.strokeStyle = color;
    g.lineWidth = lineWidth;
    g.setLineDash(dash);
    g.beginPath();
    points.forEach((p, i) => {
      const [sx, sy] = toScreen(p[0], p[2]);
      if (i) g.lineTo(sx, sy);
      else g.moveTo(sx, sy);
    });
    g.stroke();
    g.setLineDash([]);
    if (!dots) return;
    g.fillStyle = color;
    for (const p of points) {
      const [sx, sy] = toScreen(p[0], p[2]);
      g.fillRect(sx - 1.5, sy - 1.5, 3, 3);
    }
  }

  function drawWaypoints() {
    const size = Math.max(3, Math.min(6, view.scale * 0.8));
    for (const w of editor.derived.waypoints) {
      const [sx, sy] = toScreen(w.p[0], w.p[2]);
      const hot = (editor.hover?.kind === 'waypoint' && editor.hover.id === w.uid) || (editor.selection?.kind === 'waypoint' && editor.selection.id === w.uid);
      const s = hot ? size + 2 : size;
      g.beginPath();
      g.moveTo(sx, sy - s);
      g.lineTo(sx + s, sy);
      g.lineTo(sx, sy + s);
      g.lineTo(sx - s, sy);
      g.closePath();
      g.fillStyle = hot ? '#ffffff' : w.added || w.edited ? EDIT_COLORS.edited : EDIT_COLORS.waypoint;
      g.fill();
      g.lineWidth = 1.25;
      g.strokeStyle = w.inGraph ? 'rgba(0, 0, 0, .8)' : EDIT_COLORS.rejected;
      g.stroke();
    }
  }

  function drawShapes(time) {
    const shift = (time / 60) % 36;
    for (const shape of editor.state.shapes) {
      const corners = footprint(shape).map((p) => toScreen(p[0], p[2]));
      const selected = editor.selection?.kind === 'shape' && editor.selection.id === shape.id;
      const hot = editor.hover?.kind === 'shape' && editor.hover.id === shape.id;
      const eraser = shape.kind === 'eraser';
      g.beginPath();
      corners.forEach(([sx, sy], n) => (n ? g.lineTo(sx, sy) : g.moveTo(sx, sy)));
      g.closePath();
      const pattern = eraser ? hazard.eraser : hazard.solid;
      pattern.setTransform(new DOMMatrix().translateSelf(eraser ? -shift / 2 : shift, 0));
      g.fillStyle = pattern;
      g.fill();
      g.setLineDash(eraser ? [6, 4] : []);
      g.lineWidth = selected ? 2.5 : hot ? 2 : 1.5;
      g.strokeStyle = selected || hot ? '#ffffff' : eraser ? EDIT_COLORS.eraser : EDIT_COLORS.solid;
      if (!eraser && !selected) { g.shadowColor = 'rgba(255, 59, 48, .8)'; g.shadowBlur = 8; }
      g.stroke();
      g.shadowBlur = 0;
      g.setLineDash([]);
    }
  }

  function drawHandles() {
    const shape = editor.selectedShape();
    if (shape) {
      const [cx, cy] = toScreen(shape.c[0], shape.c[2]);
      const r = rotateHandle(shape);
      const [rx, ry] = toScreen(r[0], r[2]);
      g.strokeStyle = 'rgba(255, 255, 255, .7)';
      g.lineWidth = 1;
      g.beginPath();
      g.moveTo(cx, cy);
      g.lineTo(rx, ry);
      g.stroke();
      g.beginPath();
      g.arc(rx, ry, 5, 0, Math.PI * 2);
      g.fillStyle = EDIT_COLORS.draft;
      g.fill();
      g.stroke();
    }
    for (const handle of editor.handles()) {
      if (handle.kind === 'rotate') continue;
      const [sx, sy] = toScreen(handle.p[0], handle.p[2]);
      const hot = editor.hover?.kind === 'handle' && editor.hover.handle.kind === handle.kind && editor.hover.handle.index === handle.index;
      const s = hot ? 5 : 4;
      g.fillStyle = hot ? EDIT_COLORS.draft : '#ffffff';
      g.fillRect(sx - s, sy - s, s * 2, s * 2);
      g.strokeStyle = 'rgba(0, 0, 0, .8)';
      g.lineWidth = 1;
      g.strokeRect(sx - s, sy - s, s * 2, s * 2);
    }
  }

  function drawDraft() {
    const d = editor.draft;
    if (!d) return;
    g.strokeStyle = EDIT_COLORS.draft;
    g.fillStyle = EDIT_COLORS.draft;
    g.lineWidth = 2;
    if (d.kind === 'box') {
      const b = d.cursor || d.a;
      const [ax, ay] = toScreen(d.a[0], d.a[2]);
      const [bx, by] = toScreen(b[0], b[2]);
      g.setLineDash([6, 4]);
      g.strokeRect(Math.min(ax, bx), Math.min(ay, by), Math.abs(bx - ax), Math.abs(by - ay));
      g.setLineDash([]);
      return;
    }
    const points = d.cursor ? [...d.points, d.cursor] : d.points;
    g.setLineDash([6, 4]);
    g.beginPath();
    points.forEach((p, i) => {
      const [sx, sy] = toScreen(p[0], p[2]);
      if (i) g.lineTo(sx, sy);
      else g.moveTo(sx, sy);
    });
    g.stroke();
    g.setLineDash([]);
    for (const p of d.points) {
      const [sx, sy] = toScreen(p[0], p[2]);
      g.fillRect(sx - 3, sy - 3, 6, 6);
    }
  }

  function drawSpawns() {
    const radius = Math.max(3.5, Math.min(9, 0.6 * view.scale));
    scene.overlays.spawns.forEach((spawn, index) => {
      const [sx, sy] = toScreen(spawn.p[0], spawn.p[2]);
      const hot = hover?.kind === 'spawn' && hover.index === index;
      g.beginPath();
      g.arc(sx, sy, hot ? radius + 2 : radius, 0, Math.PI * 2);
      g.fillStyle = spawn.team === 1 ? scene.colors.bravo : scene.colors.alpha;
      g.fill();
      g.lineWidth = hot ? 2 : 1.25;
      g.strokeStyle = hot ? '#ffffff' : 'rgba(0, 0, 0, .75)';
      g.stroke();
    });
  }

  let replay = null;
  function drawReplay() {
    for (const shot of replay.shots) {
      const [hx, hy] = toScreen(shot.to[0], shot.to[2]);
      g.strokeStyle = `rgba(255, 70, 80, ${Math.max(0.15, shot.alpha)})`;
      g.lineWidth = 2;
      g.beginPath();
      if (shot.from) {
        const [ox, oy] = toScreen(shot.from[0], shot.from[2]);
        g.moveTo(ox, oy);
        g.lineTo(hx, hy);
      } else {
        g.moveTo(hx - 6, hy - 6); g.lineTo(hx + 6, hy + 6);
        g.moveTo(hx + 6, hy - 6); g.lineTo(hx - 6, hy + 6);
      }
      g.stroke();
    }
    g.font = '600 11px system-ui, sans-serif';
    for (const actor of replay.actors) {
      const [sx, sy] = toScreen(actor.x, actor.z);
      g.globalAlpha = actor.dead ? 0.55 : 1;
      g.beginPath();
      g.arc(sx, sy, actor.bot ? 5 : 6.5, 0, Math.PI * 2);
      g.fillStyle = actor.dead ? '#6b7380' : actor.team === 1 ? scene.colors.bravo : scene.colors.alpha;
      g.fill();
      g.lineWidth = actor.bot ? 1.25 : 2;
      g.strokeStyle = actor.bot ? 'rgba(0, 0, 0, .75)' : '#ffffff';
      g.stroke();
      if (actor.dead) {
        g.strokeStyle = '#ff4650';
        g.lineWidth = 1.5;
        g.beginPath();
        g.moveTo(sx - 3.5, sy - 3.5); g.lineTo(sx + 3.5, sy + 3.5);
        g.moveTo(sx + 3.5, sy - 3.5); g.lineTo(sx - 3.5, sy + 3.5);
        g.stroke();
      }
      g.lineWidth = 3;
      g.strokeStyle = 'rgba(0, 0, 0, .7)';
      g.strokeText(actor.name, sx + 9, sy + 4);
      g.fillStyle = '#eef2f6';
      g.fillText(actor.name, sx + 9, sy + 4);
    }
    g.globalAlpha = 1;
  }

  let animating = false;
  function draw(time = performance.now()) {
    pending = 0;
    const dpr = window.devicePixelRatio || 1;
    g.setTransform(dpr, 0, 0, dpr, 0, 0);
    g.fillStyle = scene.colors.background;
    g.fillRect(0, 0, width, height);
    const { layers } = scene;
    if (layers.collision && atlas) drawAtlas();
    if (layers.grid) drawGrid();
    drawVolumes();
    const shapes = editor.state.shapes.length > 0 && (layers.collision || editor.mode === 'collision');
    if (shapes) drawShapes(time);
    if (layers.routes || editor.mode === 'routes') drawRoutes();
    if (layers.spawns) drawSpawns();
    if (replay) drawReplay();
    if (editor.mode) { drawHandles(); drawDraft(); }
    animating = shapes;
    if (animating) requestDraw();
  }

  function pick(sx, sy) {
    const { layers, overlays } = scene;
    let best = null;
    let bestDistance = HIT_RADIUS * HIT_RADIUS;
    const consider = (x, z, kind, index) => {
      const [px, py] = toScreen(x, z);
      const d = (px - sx) ** 2 + (py - sy) ** 2;
      if (d < bestDistance) { bestDistance = d; best = { kind, index }; }
    };
    if (layers.spawns) overlays.spawns.forEach((s, i) => consider(s.p[0], s.p[2], 'spawn', i));
    if (!best && layers.routes) {
      editor.derived.routes.forEach((route, i) => {
        for (const p of route.p) consider(p[0], p[2], 'route', i);
      });
    }
    return best;
  }

  const STATUS_TEXT = { walk: 'bots walk it', special: 'mantle/vault/drop, bots skip it', steep: 'too steep, bots skip it', outside: 'cut off from the rest of the graph, bots skip it' };

  function describe(item) {
    if (!item) return '';
    if (item.kind === 'spawn') {
      const s = scene.overlays.spawns[item.index];
      return `${s.team === 1 ? 'Bravo' : 'Alpha'} spawn · height ${s.p[1].toFixed(1)} m · modes ${s.modes}`;
    }
    const r = editor.derived.routes[item.index];
    return `${r.source === 'edited' ? 'Edited' : 'Game'} bot route · ${r.p.length} points · ${STATUS_TEXT[r.status] || r.status}`;
  }

  function local(event) {
    const box = canvas.getBoundingClientRect();
    return [event.clientX - box.left, event.clientY - box.top];
  }

  function onPointerDown(event) {
    if (event.button !== 0) return;
    canvas.setPointerCapture(event.pointerId);
    const [sx, sy] = local(event);
    press = { x: event.clientX, y: event.clientY, moved: false, editing: false };
    if (editor.pointerDown(editView, sx, sy, event)) {
      press.editing = true;
      requestDraw();
      return;
    }
    drag = { x: event.clientX, y: event.clientY, cx: view.cx, cz: view.cz };
    canvas.classList.add('dragging');
  }

  function onPointerMove(event) {
    const [sx, sy] = local(event);
    if (press && Math.hypot(event.clientX - press.x, event.clientY - press.y) > CLICK_SLOP) press.moved = true;
    if (press?.editing) {
      if (press.moved) editor.pointerMove(editView, sx, sy);
    } else if (drag) {
      view.cx = drag.cx - (event.clientX - drag.x) / view.scale;
      view.cz = drag.cz + (event.clientY - drag.y) / view.scale;
      requestDraw();
    } else {
      editor.pointerMove(editView, sx, sy);
      const next = editor.mode ? null : pick(sx, sy);
      if (next?.kind !== hover?.kind || next?.index !== hover?.index) { hover = next; requestDraw(); }
    }
    const [x, z] = toWorld(sx, sy);
    let text = describe(hover);
    const h = editor.hover;
    if (!text && (h?.kind === 'route' || h?.kind === 'compiled')) {
      const index = editor.derived.routes.findIndex((r) => r.id === h.id && r.source === (h.kind === 'route' ? 'edited' : 'compiled'));
      if (index >= 0) text = describe({ kind: 'route', index });
    }
    scene.onPointer({ x, z, text });
  }

  function onPointerUp(event) {
    const [sx, sy] = local(event);
    if (press?.editing) editor.pointerUp();
    if (press && !press.moved && event.type === 'pointerup') editor.click(editView, sx, sy, event);
    press = null;
    drag = null;
    canvas.classList.remove('dragging');
  }

  function zoomAt(sx, sy, factor) {
    const [wx, wz] = toWorld(sx, sy);
    view.scale = Math.min(MAX_SCALE, Math.max(MIN_SCALE, view.scale * factor));
    const [nx, nz] = toWorld(sx, sy);
    view.cx += wx - nx;
    view.cz += wz - nz;
    requestDraw();
  }

  function onWheel(event) {
    event.preventDefault();
    const [sx, sy] = local(event);
    zoomAt(sx, sy, Math.exp(-event.deltaY * 0.0015));
  }

  function onDoubleClick(event) {
    const [sx, sy] = local(event);
    if (editor.doubleClick(editView, sx, sy)) return;
    zoomAt(sx, sy, 2);
  }

  function onContextMenu(event) {
    const [sx, sy] = local(event);
    if (editor.contextMenu(editView, sx, sy)) event.preventDefault();
  }

  canvas.addEventListener('pointerdown', onPointerDown);
  canvas.addEventListener('pointermove', onPointerMove);
  canvas.addEventListener('pointerup', onPointerUp);
  canvas.addEventListener('pointercancel', onPointerUp);
  canvas.addEventListener('pointerleave', () => { if (hover) { hover = null; requestDraw(); } });
  canvas.addEventListener('wheel', onWheel, { passive: false });
  canvas.addEventListener('dblclick', onDoubleClick);
  canvas.addEventListener('contextmenu', onContextMenu);

  let fitted = false;
  const observer = new ResizeObserver(() => {
    const dpr = window.devicePixelRatio || 1;
    width = host.clientWidth;
    height = host.clientHeight;
    canvas.width = Math.max(1, Math.round(width * dpr));
    canvas.height = Math.max(1, Math.round(height * dpr));
    if (!fitted && width && height) { fitted = true; fit(); } else requestDraw();
  });
  observer.observe(host);

  return {
    fit,
    redraw: requestDraw,
    redrawEdits: requestDraw,
    setReplay(state) {
      replay = state;
      requestDraw();
    },
    destroy() {
      observer.disconnect();
      if (pending) cancelAnimationFrame(pending);
      pending = -1;
      canvas.remove();
    },
  };
}
