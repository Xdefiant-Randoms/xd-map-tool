import { api } from '../api.js';
import { ask, clear, el, plural, toast } from '../ui.js';
import { pageHead } from './common.js';
import { drawEditPanel } from './map_edit_panel.js';
import { createMap2d } from './world2d.js';
import { EDIT_COLORS, createEditor } from './world_edit.js';
import { buildCollisionIndex, loadCollision, parseXdcol } from './world_geo.js';

const LAYERS = [
  { id: 'art', label: 'Real art', hint: '3D, maps with a baked scene', on: true },
  { id: 'collision', label: 'Collision', hint: 'Atlas in 2D; over the art in 3D, a red hazard overlay', on: true },
  { id: 'routes', label: 'Bot routes', on: true },
  { id: 'spawns', label: 'Team spawns', on: true },
  { id: 'kill', label: 'Kill volumes', on: true },
  { id: 'water', label: 'Water', on: false },
  { id: 'boundary', label: 'Map boundary', on: true },
  { id: 'grid', label: 'Grid', hint: '2D only', on: false },
];

const KINDS = {
  viewer: {
    edit: null,
    blurb: 'Baked world collision with the authored spawns, bot routes and volumes. 2D is the top-down atlas; 3D is the collision mesh and the real art. Read-only: the Waypoint and Collision editors change them.',
  },
  waypoints: {
    edit: 'routes', panel: 'Waypoints', what: 'bot route edits',
    blurb: 'Draw and change the bot walk routes and waypoints on a map. Saving writes only this map\'s route edits; bots in running matches re-plan onto them.',
  },
  collision: {
    edit: 'collision', panel: 'Collision', what: 'collision edits',
    blurb: 'Add collision with boxes and walls, or erase baked collision with boxes. Saving writes only this map\'s collision edits. Bot routes are shown for context and edited in the Waypoint editor.',
    layerHints: { routes: 'Read-only here' },
  },
  replay: {
    edit: null, replay: true, prefsKey: 'xd.map-replay',
    layers: { routes: false, spawns: false, kill: false, boundary: false },
  },
};

const PREFS_KEY = 'xd.map-viewer';
let sharedUid = null;

function readPrefs(key) {
  try {
    return JSON.parse(localStorage.getItem(key)) || {};
  } catch {
    return {};
  }
}

function writePrefs(key, prefs) {
  try {
    localStorage.setItem(key, JSON.stringify(prefs));
  } catch { }
}

function palette() {
  const css = getComputedStyle(document.documentElement);
  const token = (name, fallback) => css.getPropertyValue(name).trim() || fallback;
  return {
    background: '#0e1014',
    alpha: token('--alpha', '#4ba3ff'),
    bravo: token('--bravo', '#ff8a3d'),
    route: '#5fd3dc',
    volume: {
      kill: { fill: 'rgba(226, 54, 63, .06)', stroke: '#e2363f', solid: '#e2363f' },
      water: { fill: 'rgba(75, 163, 255, .14)', stroke: '#4ba3ff', solid: '#4ba3ff' },
      deep_water: { fill: 'rgba(40, 90, 210, .24)', stroke: '#3d6fe0', solid: '#3d6fe0' },
      boundary: { fill: null, stroke: '#f0b34a', solid: '#f0b34a' },
    },
  };
}

function playableFrame(map, overlays) {
  let x0 = Infinity, z0 = Infinity, x1 = -Infinity, z1 = -Infinity, y = 0, n = 0, floor = Infinity;
  const add = (x, yy, z) => {
    x0 = Math.min(x0, x); x1 = Math.max(x1, x); z0 = Math.min(z0, z); z1 = Math.max(z1, z);
    y += yy; n++;
    floor = Math.min(floor, yy);
  };
  for (const s of overlays.spawns) add(s.p[0], s.p[1], s.p[2]);
  for (const r of overlays.routes) for (let i = 0; i < r.p.length; i += 3) add(r.p[i], r.p[i + 1], r.p[i + 2]);
  if (n) return { frame: [x0 - 20, z0 - 20, x1 + 20, z1 + 20], height: y / n, floor };
  if (map.bounds) {
    const [bx0, by0, bz0, bx1, by1, bz1] = map.bounds;
    return { frame: [bx0, bz0, bx1, bz1], height: (by0 + by1) / 2 };
  }
  return { frame: [-100, -100, 100, 100], height: 0 };
}

function megabytes(bytes) {
  return `${(bytes / (1024 * 1024)).toFixed(1)} MB`;
}

function legendRow(color, text) {
  return el('div', {}, el('span', { class: 'world-swatch', style: { background: color } }), text);
}

function mountWorkspace(root, page) {
  const { kind } = page;
  const prefsKey = kind.prefsKey || PREFS_KEY;
  const prefs = readPrefs(prefsKey);
  const layers = Object.fromEntries(LAYERS.map((l) => [l.id, prefs.layers?.[l.id] ?? kind.layers?.[l.id] ?? l.on]));
  const frameFor = (m, o) => page.frame?.(m, o) || playableFrame(m, o);
  let mode = prefs.mode === '3d' ? '3d' : '2d';
  let maps = [];
  let map = null;
  let overlays = null;
  let renderer = null;
  let editor = null;
  let editsReady = false;
  let geoLoading = null;
  let token = 0;
  let alive = true;
  let abort = null;

  const stage = el('div', { class: 'world-stage' });
  const readout = el('div', { class: 'world-readout', hidden: true });
  const artStatus = el('div', { class: 'world-art-status', hidden: true });
  let artLoading = 0;
  const select = el('select', { 'aria-label': 'Map' });
  const modeButtons = ['2d', '3d'].map((m) => el('button', { type: 'button', 'aria-pressed': String(m === mode), onclick: () => setMode(m) }, m.toUpperCase()));
  const fitButton = el('button', { class: 'btn', type: 'button', onclick: () => renderer?.fit() }, 'Fit');
  const layerList = el('div', { class: 'world-layers' });
  const cutValue = el('b', {}, 'off');
  const cutInput = el('input', { type: 'range', min: 0, max: 1000, value: 1000, 'aria-label': 'Cut height' });
  const cutButtons = el('div', { class: 'world-cut-presets' },
    el('button', { class: 'btn small', type: 'button', onclick: () => cutToPlayFloors() }, 'Play floors'),
    el('button', { class: 'btn small quiet', type: 'button', onclick: () => { cutInput.value = 1000; applyCut(); } }, 'Off'));
  let navigation = 'orbit';
  const navButtons = ['orbit', 'fly'].map((m) => el('button', { type: 'button', 'aria-pressed': String(m === navigation),
    onclick: () => setNavigation(m) }, m === 'orbit' ? 'Orbit' : 'Fly'));
  const navRow = el('div', { class: 'world-nav', hidden: true },
    el('span', {}, 'Camera', el('small', {}, 'Fly: drag to look, WASD move, Space/C up/down, Shift faster')),
    el('div', { class: 'world-mode', role: 'group', 'aria-label': 'Camera' }, navButtons));
  const cutRow = el('div', { class: 'world-cut', hidden: true },
    el('span', {}, 'Cut height', el('small', {}, '3D: hides everything above, for roofs and upper floors')), cutValue, cutInput, cutButtons);
  const facts = el('dl', { class: 'world-facts' });
  const help = el('p', { class: 'world-help faint' });
  const editPanel = el('div', { class: 'world-edit' });
  const legend = [
    ['var(--alpha)', 'Alpha spawn'], ['var(--bravo)', 'Bravo spawn'],
    ['#5fd3dc', 'Bot route (dashed: authored, not navmesh)'],
    kind.edit ? [EDIT_COLORS.edited, kind.edit === 'routes' ? 'Edited bot route / waypoint' : 'Edited bot route'] : null,
    [EDIT_COLORS.rejected, 'Route bots will not walk (steep or cut off)'],
    kind.edit === 'collision' ? [EDIT_COLORS.solid, 'Added collision (hazard stripes)'] : null,
    kind.edit === 'collision' ? [EDIT_COLORS.eraser, 'Collision eraser'] : null,
    ['#e2363f', 'Kill volume'], ['#4ba3ff', 'Water'], ['#f0b34a', 'Map boundary'],
  ].filter(Boolean);
  const side = el('aside', { class: 'world-side' },
    page.sideTop || null,
    kind.edit ? el('section', { class: 'panel' }, el('h2', {}, kind.panel), editPanel) : null,
    el('section', { class: 'panel' }, el('h2', {}, 'Layers'), layerList, cutRow, navRow),
    kind.replay ? null : el('section', { class: 'panel' }, el('h2', {}, 'This map'), facts, help),
    kind.replay ? null : el('section', { class: 'panel world-legend' }, el('h2', {}, 'Legend'), legend.map(([color, text]) => legendRow(color, text)),
      el('p', { class: 'faint' }, 'Collision colour runs dark (low) to sand (high); over the real art it turns into red hazard stripes (blue: bullets only, orange: players only, green: soft cover that bullets pass). Black in the atlas is ground the bake is missing.')));

  const viewModes = el('div', { class: 'world-mode', role: 'group', 'aria-label': 'View mode' }, modeButtons);
  const viewer = el('div', { class: 'world-viewer' }, el('div', { class: 'world-stage-wrap' }, stage, readout, artStatus, page.stageOverlay || null), side);
  if (page.head === false) root.append(el('div', { class: 'world-toolbar' }, viewModes, fitButton), viewer);
  else root.append(pageHead(page.title, kind.blurb, select, viewModes, fitButton), viewer);
  clear(stage, el('div', { class: 'world-message' }, 'Loading maps…'));

  function savePrefs() {
    writePrefs(prefsKey, { mode, layers, uid: page.fixedMap ? undefined : map?.uid });
  }

  function drawLayers() {
    const counts = overlays ? {
      routes: overlays.routes.length, spawns: overlays.spawns.length,
      kill: overlays.volumes.filter((v) => v.kind === 'kill').length,
      water: overlays.volumes.filter((v) => v.kind === 'water' || v.kind === 'deep_water').length,
      boundary: overlays.volumes.filter((v) => v.kind === 'boundary').length,
    } : {};
    clear(layerList, LAYERS.map((layer) => {
      const hint = kind.layerHints?.[layer.id] ?? layer.hint;
      const input = el('input', { type: 'checkbox', checked: layers[layer.id] });
      input.addEventListener('change', () => {
        layers[layer.id] = input.checked;
        savePrefs();
        renderer?.redraw();
        if (layer.id === 'art' && input.checked) ensureArt();
      });
      return el('label', { class: 'switch world-layer' }, input,
        el('span', {}, layer.label, hint ? el('small', {}, hint) : null),
        counts[layer.id] !== undefined ? el('b', {}, String(counts[layer.id])) : null);
    }));
  }

  function drawFacts() {
    const rows = [['Map UID', map.uid]];
    if (map.bounds) {
      const [x0, y0, z0, x1, y1, z1] = map.bounds;
      rows.push(['Collision', `${Number(map.triangles).toLocaleString()} triangles`]);
      rows.push(['Bake size', `${Math.round(x1 - x0)} × ${Math.round(z1 - z0)} m, ${Math.round(y1 - y0)} m tall`]);
    } else rows.push(['Collision', 'No bake on the server']);
    rows.push(['Atlas', map.atlas ? 'Generated' : 'Not generated (tools/collisions/build_map_atlas.py)']);
    rows.push(['Real art', map.hasArt ? 'Baked, shown in 3D' : 'Not baked (tools/collisions/build_map_scene.py)']);
    if (overlays?.graph && kind.edit !== 'collision') {
      const g = overlays.graph;
      rows.push(['Bot graph', `${g.nodes} waypoints, ${g.edges} walkable routes on the server${g.edited || g.removed ? ` (${g.edited} edited, ${g.removed} game routes removed)` : ''}`]);
    }
    clear(facts, rows.map(([k, v]) => [el('dt', {}, k), el('dd', {}, v)]));
    help.textContent = mode === '2d'
      ? 'Drag to pan, scroll to zoom, double-click to zoom in. Hover a spawn or route for details.'
      : 'Left-drag to orbit, right-drag to pan, scroll to zoom, arrow keys to move. Double-click a surface to orbit around it. Turn Collision off to see the art alone.';
  }

  let panelPending = 0;
  function requestPanel() {
    if (kind.edit && !panelPending) panelPending = requestAnimationFrame(() => { panelPending = 0; if (alive) drawPanel(); });
  }

  function drawPanel() {
    drawEditPanel(editPanel, { editor, ready: editsReady, geoLoading: Boolean(geoLoading), onSave: save, onRevert: revert });
    stage.dataset.tool = editsReady && editor?.mode ? editor.tool : '';
  }

  async function save() {
    try {
      const results = await editor.save();
      const said = [];
      if (results.collision) {
        const r = results.collision;
        said.push(`Collision: ${plural(r.shapes, 'shape')}${r.live ? `, live now (${r.cleared} baked triangles cleared, ${r.added} added)` : ', applied when a match loads this map'}`);
      }
      if (results.routes) {
        const g = results.routes.graph;
        said.push(`Bot routes: ${g.nodes} waypoints and ${g.edges} walkable routes; bots in running matches re-plan now`);
        if (overlays) overlays.graph = g;
        drawFacts();
      }
      toast(said.join('. ') || 'Nothing to save.', 'ok');
    } catch (error) {
      toast(error.message, 'bad');
    }
    requestPanel();
  }

  async function revert() {
    const ok = await ask({ title: 'Revert edits?', body: 'Unsaved changes on this map are lost; the saved edits reload from the server.', confirm: 'Revert', danger: true });
    if (!ok) return;
    try {
      await editor.load();
    } catch (error) {
      toast(error.message, 'bad');
    }
  }

  function onEditorChange(what) {
    renderer?.redrawEdits?.();
    if (what !== 'hover') requestPanel();
  }

  async function ensureGeo() {
    if (!kind.edit || !editor || editor.geo || geoLoading || !map?.bounds) return;
    const target = editor;
    geoLoading = (async () => {
      try {
        requestPanel();
        const buffer = await loadCollision(map.uid);
        if (target !== editor) return;
        await new Promise((resolve) => setTimeout(resolve));
        target.geo = buildCollisionIndex(parseXdcol(buffer));
        renderer?.redrawEdits?.();
      } catch (error) {
        if (target === editor) toast(`Collision for editing failed to load: ${error.message}`, 'bad');
      } finally {
        geoLoading = null;
        requestPanel();
      }
    })();
  }

  function onKey(event) {
    if (!editor?.mode) return;
    const target = event.target;
    if (target instanceof HTMLInputElement || target instanceof HTMLSelectElement || target instanceof HTMLTextAreaElement || target?.isContentEditable) return;
    if (editor.key(event)) event.preventDefault();
  }
  window.addEventListener('keydown', onKey);

  function beforeUnload(event) {
    if (editor?.dirty()) event.preventDefault();
  }
  window.addEventListener('beforeunload', beforeUnload);

  async function confirmDiscard(action) {
    if (!editor?.dirty()) return true;
    return Boolean(await ask({ title: 'Leave unsaved edits?', body: `${map.name} has unsaved ${kind.what}. ${action} discards them.`, confirm: 'Discard and continue', danger: true }));
  }

  function cutHeight() {
    const value = Number(cutInput.value);
    if (!map?.bounds || value >= 1000) return null;
    const top = map.bounds[4];
    const bottom = Math.min(top, overlays ? (playableFrame(map, overlays).floor ?? map.bounds[1]) - 2 : map.bounds[1]);
    return bottom + (top - bottom) * (value / 1000);
  }

  function applyCut() {
    const height = cutHeight();
    cutValue.textContent = height === null ? 'off' : `${height.toFixed(1)} m`;
    renderer?.setCut?.(height);
  }

  cutInput.addEventListener('input', applyCut);

  function cutToPlayFloors() {
    if (!map?.bounds || !overlays) return;
    let highest = -Infinity;
    for (const s of overlays.spawns) highest = Math.max(highest, s.p[1]);
    for (const r of overlays.routes) for (let i = 1; i < r.p.length; i += 3) highest = Math.max(highest, r.p[i]);
    if (!Number.isFinite(highest)) return;
    const top = map.bounds[4];
    const bottom = Math.min(top, (playableFrame(map, overlays).floor ?? map.bounds[1]) - 2);
    const target = highest + 4;
    cutInput.value = String(top > bottom ? Math.max(0, Math.min(999, Math.round(((target - bottom) / (top - bottom)) * 1000))) : 1000);
    applyCut();
  }

  function setNavigation(next) {
    navigation = next;
    navButtons.forEach((b, i) => b.setAttribute('aria-pressed', String(['orbit', 'fly'][i] === navigation)));
    renderer?.setNavigation?.(navigation);
  }

  function showMessage(text) {
    renderer?.destroy();
    renderer = null;
    readout.hidden = true;
    artStatus.hidden = true;
    clear(stage, el('div', { class: 'world-message' }, text));
    page.onRenderer?.(null);
  }

  function onPointer({ x, z, text }) {
    readout.hidden = false;
    readout.textContent = `X ${x.toFixed(1)}  Z ${z.toFixed(1)}${text ? `  ·  ${text}` : ''}`;
  }

  async function mount() {
    const mine = ++token;
    abort?.abort();
    abort = null;
    renderer?.destroy();
    renderer = null;
    readout.hidden = true;
    drawFacts();
    cutRow.hidden = mode !== '3d' || !map.bounds;
    navRow.hidden = cutRow.hidden;
    navigation = 'orbit';
    navButtons.forEach((b, i) => b.setAttribute('aria-pressed', String(i === 0)));
    const { frame, height } = frameFor(map, overlays);
    const scene = { map, overlays, layers, colors: palette(), frame, frameHeight: height, onPointer, editor };
    if (mode === '2d') {
      clear(stage);
      renderer = createMap2d(stage, scene);
      page.onRenderer?.(renderer);
      ensureGeo();
      return;
    }
    if (!map.bounds) {
      showMessage('This map has no collision bake on the server, so there is nothing to show in 3D.');
      return;
    }
    const bar = el('i');
    const status = el('span', {}, 'Loading the 3D viewer…');
    clear(stage, el('div', { class: 'world-message' }, status, el('div', { class: 'world-progress' }, bar)));
    try {
      const viewer = await import('./world3d.js');
      if (mine !== token) return;
      abort = new AbortController();
      await geoLoading;
      if (mine !== token) return;
      const buffer = await loadCollision(map.uid, (received, total) => {
        if (mine !== token) return;
        status.textContent = `Downloading collision · ${megabytes(received)}${total ? ` of ${megabytes(total)}` : ''}`;
        if (total) bar.style.width = `${Math.min(100, (received / total) * 100)}%`;
      }, abort.signal);
      if (mine !== token) return;
      status.textContent = `Building ${Number(map.triangles).toLocaleString()} triangles…`;
      await new Promise((resolve) => requestAnimationFrame(() => setTimeout(resolve)));
      if (mine !== token) return;
      const parsed = parseXdcol(buffer);
      clear(stage);
      renderer = viewer.createMap3d(stage, scene, parsed);
      page.onRenderer?.(renderer);
      applyCut();
      ensureArt();
      ensureGeo();
    } catch (error) {
      if (mine === token && error.name !== 'AbortError') showMessage(error.message || 'The 3D viewer failed to start.');
    }
  }

  async function ensureArt() {
    if (mode !== '3d' || !renderer?.setArt || renderer.hasArt || !map?.hasArt || !layers.art) return;
    const mine = token;
    if (artLoading === mine) return;
    artLoading = mine;
    artStatus.hidden = false;
    artStatus.textContent = 'Loading real art…';
    try {
      const viewer = await import('./world3d.js');
      const group = await viewer.loadArt(map.uid, (received, total) => {
        if (mine === token) artStatus.textContent = `Loading real art · ${megabytes(received)}${total ? ` of ${megabytes(total)}` : ''}`;
      });
      if (mine !== token || !renderer?.setArt) return;
      renderer.setArt(group);
      artStatus.hidden = true;
    } catch (error) {
      if (mine === token) artStatus.textContent = `Real art failed to load: ${error.message || error}`;
    } finally {
      if (artLoading === mine) artLoading = 0;
    }
  }

  async function hasArt(uid) {
    try {
      const response = await fetch(`/assets/scene/${encodeURIComponent(uid)}/scene.glb`, { method: 'HEAD', credentials: 'same-origin' });
      return response.ok;
    } catch {
      return false;
    }
  }

  async function selectMap(uid) {
    if (!(await confirmDiscard('Switching maps'))) { select.value = map.uid; return; }
    map = maps.find((m) => m.uid === uid) || maps[0];
    cutInput.value = 1000;
    select.value = map.uid;
    if (!page.fixedMap) {
      sharedUid = map.uid;
      history.replaceState(null, '', `#/${page.id}/${map.uid}`);
    }
    savePrefs();
    const mine = ++token;
    overlays = null;
    editor = null;
    editsReady = false;
    geoLoading = null;
    drawLayers();
    requestPanel();
    showMessage(`Loading ${map.name}…`);
    try {
      const [data, art] = await Promise.all([api(`/api/admin/world/overlays?map=${map.uid}`), hasArt(map.uid)]);
      if (!alive || mine !== token) return;
      map.hasArt = art;
      overlays = data;
      const created = createEditor({ map, overlays, frameHeight: frameFor(map, overlays).height, mode: kind.edit, onChange: onEditorChange });
      editor = created;
      drawLayers();
      mount();
      try {
        if (!kind.replay) await created.load();
      } catch (error) {
        toast(`Saved edits for this map could not be read: ${error.message}`, 'bad');
      }
      if (!alive || editor !== created) return;
      editsReady = true;
      renderer?.redraw();
      requestPanel();
    } catch (error) {
      if (alive && mine === token) showMessage(error.message);
    }
  }

  function setMode(next) {
    if (next === mode) return;
    mode = next;
    modeButtons.forEach((b, i) => b.setAttribute('aria-pressed', String(['2d', '3d'][i] === mode)));
    savePrefs();
    if (map && overlays) mount();
  }

  select.addEventListener('change', () => selectMap(select.value));

  api('/api/admin/world/maps').then((data) => {
    if (!alive) return;
    maps = data.maps.slice().sort((a, b) => a.name.localeCompare(b.name));
    if (!maps.length) {
      showMessage('No maps found. The catalog lists none and the server has no collision/ folder.');
      return;
    }
    clear(select, maps.map((m) => el('option', { value: m.uid },
      `${m.name}${m.collision ? '' : ' (no bake)'} · ${plural(m.routes, 'route')}`)));
    if (page.fixedMap) {
      if (maps.some((m) => m.uid === page.fixedMap)) selectMap(page.fixedMap);
      else showMessage("This server has no collision bake or atlas for the recording's map.");
      return;
    }
    const fromHash = location.hash.split('/')[2]?.toUpperCase();
    const initial = [fromHash, sharedUid, prefs.uid].find((uid) => maps.some((m) => m.uid === uid))
      || maps.find((m) => m.collision)?.uid || maps[0].uid;
    selectMap(initial);
  }).catch((error) => { if (alive) showMessage(error.message); });

  return {
    canLeave: () => confirmDiscard('Leaving this page'),
    unmount() {
      alive = false;
      token++;
      abort?.abort();
      renderer?.destroy();
      window.removeEventListener('keydown', onKey);
      window.removeEventListener('beforeunload', beforeUnload);
    },
  };
}

export function createMapPage(kindId, { id, title, icon, group }) {
  let current = null;
  return {
    id, title, icon, group,
    render(root) {
      const instance = mountWorkspace(root, { id, title, kind: KINDS[kindId] });
      current = instance;
      return () => {
        instance.unmount();
        if (current === instance) current = null;
      };
    },
    canLeave: () => (current ? current.canLeave() : true),
  };
}

export function mountMapReplay(root, options) {
  return mountWorkspace(root, { ...options, id: 'replay', title: 'Replay', head: false, kind: KINDS.replay });
}
