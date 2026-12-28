import { el, clear, toast } from './core/dom.js';
import { api, apiBytes, post } from './core/api.js';
import { store, findEntity } from './core/store.js';
import { createViewport } from './view/viewport.js';
import { createNativeView } from './view/native_view.js';
import { createGameplayLayer } from './view/gameplay_layer.js';
import { parseSceneMesh, parseSceneModels, parseXdcol } from './view/scene_data.js';
import { createInspector } from './ui/inspector.js';
import { appendLogs } from './pages/log.js';

import homePage from './pages/home.js';
import importPage from './pages/import.js';
import capturePage from './pages/capture.js';
import modelsPage from './pages/models.js';
import materialsPage from './pages/materials.js';
import collisionPage from './pages/collision.js';
import gameplayPage from './pages/gameplay.js';
import zombiesPage from './pages/zombies.js';
import waypointsPage from './pages/waypoints.js';
import lightingPage from './pages/lighting.js';
import validatePage from './pages/validate.js';
import buildPage from './pages/build.js';
import xdefiantPage from './pages/xdefiant.js';
import logPage from './pages/log.js';

const PAGES = [homePage, capturePage, importPage, modelsPage, materialsPage, collisionPage, gameplayPage, zombiesPage, waypointsPage, lightingPage, validatePage, buildPage, xdefiantPage, logPage];

document.getElementById('win-min').addEventListener('click', () => post('window.minimize'));
document.getElementById('win-max').addEventListener('click', () => post('window.maximize'));
document.getElementById('win-close').addEventListener('click', () => confirmClose());
window.addEventListener('error', (e) => post(`js.error:${e.message} @ ${e.filename}:${e.lineno}`));
window.addEventListener('unhandledrejection', (e) => post(`js.error:unhandled rejection: ${e.reason?.stack ?? e.reason}`));

const statusHint = document.getElementById('status-hint');
const statusSelection = document.getElementById('status-selection');
const statusCamera = document.getElementById('status-camera');
const toolBanner = document.getElementById('tool-banner');

const view = createViewport(document.getElementById('viewport'), {
  onPick(entity) {
    store.select(entity?.selection ?? null);
  },
  onTransformLive() {
    layer.refreshHighlight();
  },
  onTransformCommit(object) {
    const sel = object.userData.selection;
    if (!sel) return;
    const t = layer.transformOf(object, sel.kind);
    store.change(`Move ${sel.kind}`, (p) => {
      const item = findEntity(p, sel);
      if (!item) return;
      item.p = t.p;
      if (sel.kind === 'placed') {
        item.rot = t.rot;
        item.scale = t.scale;
      } else if (sel.kind === 'volume' || sel.kind === 'blocker' || sel.kind === 'zzone') {
        item.yaw = t.yaw;
        item.size = t.size;
      } else if (sel.kind === 'spawn' || sel.kind === 'zspawner') {
        item.yaw = t.yaw;
      }
    });
  },
  onTool(tool) {
    toolBanner.hidden = !tool;
    if (tool) {
      clear(toolBanner).append(el('b', {}, tool.label ?? 'Tool'), ' ', tool.hint ?? 'Click in the viewport.', ' ', el('span', { class: 'faint' }, 'Esc to stop.'));
    }
    setHint(tool ? (tool.hint ?? '') : '');
  },
  onStats(stats) {
    const c = stats.camera;
    statusCamera.textContent = `${c.x.toFixed(1)}, ${c.y.toFixed(1)}, ${c.z.toFixed(1)} m · ${stats.fps} fps · ${stats.triangles.toLocaleString()} tris`;
  },
  onCameraMode(mode) {
    toolbar.camera.textContent = mode === 'fly' ? 'Fly (WASD)' : 'Orbit';
    setHint(mode === 'fly' ? 'Fly camera: hold right mouse to look, WASD to move, Q/E down/up, Shift for speed. Tab to return to orbit.' : '');
  },
  onGizmoMode(mode) {
    for (const [id, b] of Object.entries(toolbar.gizmo)) b.classList.toggle('on', id === mode);
  },
});
const nativeView = createNativeView(view);
const layer = createGameplayLayer(view);

function setHint(text) {
  statusHint.textContent = text || 'Ready.';
}

const toolbar = { layers: {}, gizmo: {} };
{
  const bar = document.getElementById('viewport-bar');
  const toggle = (label, layerName, on, tip) => {
    const b = el('button', { type: 'button', class: `toggle${on ? ' on' : ''}`, title: tip }, label);
    b.addEventListener('click', () => setLayer(layerName, !b.classList.contains('on')));
    toolbar.layers[layerName] = b;
    return b;
  };
  const gizmoButton = (label, mode, tip) => {
    const b = el('button', { type: 'button', class: `toggle${mode === 'translate' ? ' on' : ''}`, title: tip }, label);
    b.addEventListener('click', () => view.setGizmoMode(mode));
    toolbar.gizmo[mode] = b;
    return b;
  };
  toolbar.camera = el('button', { type: 'button', class: 'toggle', title: 'Orbit / fly camera (Tab)' }, 'Orbit');
  toolbar.camera.addEventListener('click', () => view.setCameraMode(view.cameraMode === 'fly' ? 'orbit' : 'fly'));
  toolbar.snap = el('button', { type: 'button', class: 'toggle', title: 'Snap moves to 0.5 m and turns to 15° (G)' }, 'Snap');
  toolbar.snap.addEventListener('click', () => setSnap(!toolbar.snap.classList.contains('on')));
  const frameButton = el('button', { type: 'button', class: 'toggle', title: 'Frame selection, or the play area (F)' }, 'Frame');
  frameButton.addEventListener('click', frame);
  const detail = el('select', { class: 'toggle detail-select', title: 'Model draw distance: lower is faster' },
    [['Low', 0.01], ['Normal', 0.004], ['High', 0.0015], ['All', 0]].map(([label, value]) => el('option', { value, selected: value === 0.004 }, `Detail: ${label}`)));
  detail.addEventListener('change', () => { view.setDetail(Number(detail.value)); nativeView.setDetail(Number(detail.value)); });
  toolbar.game = el('button', { type: 'button', class: 'toggle game-toggle', title: 'Game-quality view (Filament): shadows, ambient occlusion, sky lighting. Edit tools need it off (V)' }, 'Game view');
  toolbar.game.addEventListener('click', () => setGameView(!nativeView.enabled));
  bar.append(
    el('div', { class: 'bar-group' },
      toolbar.game,
      toggle('Map', 'render', true, 'Imported brushes and patches'),
      toggle('Models', 'models', true, 'Imported model placements'),
      toggle('Collision', 'collision', false, 'Collision overlay: red blocks all, blue players only, amber bullets only'),
      toggle('Gameplay', 'gameplay', true, 'Spawns, objectives, volumes, blockers'),
      toggle('Waypoints', 'waypoints', true, 'Bot waypoint graph'),
      toggle('Placed', 'placed', true, 'Models you placed'),
      toggle('Sky', 'sky', true, 'Skybox')),
    el('div', { class: 'bar-group' },
      gizmoButton('Move', 'translate', 'Move (1)'), gizmoButton('Rotate', 'rotate', 'Rotate (2)'), gizmoButton('Scale', 'scale', 'Scale (3)'),
      toolbar.snap, frameButton, detail, toolbar.camera));
}

function setGameView(on) {
  toolbar.game.classList.toggle('on', on);
  nativeView.setLighting(store.project?.lighting);
  nativeView.setEnabled(on);
  if (!on && webglStale) {
    uploadWebGlScene().then(() => setHint('Edit view ready.')).catch((e) => toast(e.message, 'error'));
  }
}

let collisionLoaded = false;
async function setLayer(name, on) {
  toolbar.layers[name]?.classList.toggle('on', on);
  view.setVisible(name, on);
  if (name === 'collision' && on && !collisionLoaded) await reloadCollision();
}

async function reloadCollision() {
  try {
    view.setCollision(parseXdcol(await apiBytes('tool/scene/collision')));
    collisionLoaded = true;
  } catch (error) {
    toast(error.message, 'error');
  }
}

function setSnap(on) {
  toolbar.snap.classList.toggle('on', on);
  view.setSnap(on ? 0.5 : 0);
}

function frame() {
  const object = layer.objectFor(store.selection);
  const box = new view.THREE.Box3();
  if (object) box.setFromObject(object).expandByScalar(4);
  else for (const child of view.groups.gameplay.children) box.expandByObject(child);
  if (box.isEmpty()) box.setFromObject(view.groups.render);
  view.frameBox(box);
}

let playBox = null;
let webglStale = false;
async function uploadWebGlScene() {
  setHint('Uploading geometry…');
  view.setMaterials(await api('tool/scene/materials'));
  const mesh = await apiBytes('tool/scene/mesh');
  const box = view.setMesh(parseSceneMesh(mesh));
  setHint('Uploading models…');
  const models = await apiBytes('tool/scene/models');
  const kinds = (await api('tool/state')).scene?.modelKinds ?? {};
  view.setModels(parseSceneModels(models), kinds);
  webglStale = false;
  return { bytes: mesh.byteLength + models.byteLength, box };
}
async function loadMap(name, options = {}) {
  setHint(`Building ${name}…`);
  const state = await api('tool/load', { map: name, ...options });
  let geometryBytes = 0;
  let worldBox = null;
  if (nativeView.enabled) {
    webglStale = true;
  } else {
    ({ bytes: geometryBytes, box: worldBox } = await uploadWebGlScene());
  }
  collisionLoaded = false;
  if (view.groups.collision.visible) await reloadCollision();
  await store.load();
  document.getElementById('viewport-empty').hidden = true;
  playBox = new view.THREE.Box3();
  for (const spawn of store.project.spawns) playBox.expandByPoint(new view.THREE.Vector3(...spawn.p));
  if (!playBox.isEmpty() || worldBox) view.frameBox(playBox.isEmpty() ? worldBox : playBox.clone().expandByScalar(20));
  setHint(geometryBytes ? `${name} loaded: ${(geometryBytes / 1048576).toFixed(1)} MB of geometry.` : `${name} loaded (Game view).`);
  nativeView.reload();
  refreshTitle(state);
  return state;
}

const saveButton = document.getElementById('btn-save');
const undoButton = document.getElementById('btn-undo');
const redoButton = document.getElementById('btn-redo');
let lastState = null;

function refreshTitle(state) {
  if (state) lastState = state;
  const name = store.project?.name ?? lastState?.scene?.name;
  document.getElementById('title-project').textContent = name ? `${name}${lastState?.projectFile ? ` · ${lastState.projectFile}` : ''}` : 'No map loaded';
  document.getElementById('title-dirty').hidden = !store.dirty;
  saveButton.disabled = !store.project;
  undoButton.disabled = !store.canUndo;
  redoButton.disabled = !store.canRedo;
  undoButton.title = store.canUndo ? `Undo ${store.undoLabel} (Ctrl+Z)` : 'Undo (Ctrl+Z)';
  redoButton.title = store.canRedo ? `Redo ${store.redoLabel} (Ctrl+Y)` : 'Redo (Ctrl+Y)';
}

let lastBlockers = null;
let lastMaterials = null;
store.on((project, reason) => {
  layer.sync(project);
  view.setLighting(project?.lighting);
  nativeView.setLighting(project?.lighting);
  applyMaterialOverrides(project);
  refreshTitle();
  const blockers = JSON.stringify(project?.blockers ?? []);
  const materials = JSON.stringify(project?.materials ?? {});
  const collisionInputsChanged = blockers !== lastBlockers || materials !== lastMaterials;
  lastBlockers = blockers;
  lastMaterials = materials;
  if (reason === 'load' || !collisionInputsChanged) return;
  if (view.groups.collision.visible) setTimeout(reloadCollision, 450);
  else collisionLoaded = false;
});

store.onSelect((sel) => {
  layer.select(sel, store.project);
  const item = findEntity(store.project, sel);
  statusSelection.textContent = item ? `${sel.kind} #${item.id} at ${item.p.map((v) => v.toFixed(1)).join(', ')}` : '';
});

function applyMaterialOverrides(project) {
  const overrides = project?.materials ?? {};
  for (const mesh of view.groups.render.children) {
    const o = overrides[mesh.userData.material];
    mesh.visible = !o?.hidden;
  }
  for (const mesh of view.groups.models.children) {
    const o = overrides[mesh.material?.name];
    mesh.visible = !o?.hidden;
  }
}

async function save() {
  if (!store.project) return;
  try {
    const result = await store.save();
    toast(`Saved ${result.file}`, 'ok');
  } catch (error) {
    toast(error.message, 'error');
  }
}

function undo() {
  const label = store.undo();
  if (label) setHint(`Undid: ${label}`);
}

function redo() {
  const label = store.redo();
  if (label) setHint(`Redid: ${label}`);
}

saveButton.addEventListener('click', save);
undoButton.addEventListener('click', undo);
redoButton.addEventListener('click', redo);

const inspector = createInspector(document.getElementById('inspector'));

const rail = document.getElementById('rail');
const dock = document.getElementById('dock');
const fullPage = document.getElementById('full-page');
const frameNode = document.getElementById('frame');
const mounted = new Map();
let currentPage = null;

const ctx = {
  view, layer, store, api, apiBytes, toast, setHint, loadMap, reloadCollision, setLayer, frame,
  goto: (id) => { location.hash = `#/${id}`; },
  get playBox() { return playBox; },
  get state() { return lastState; },
  refreshTitle,
};

for (const page of PAGES) {
  if (page.separator) rail.append(el('div', { class: 'rail-sep' }));
  rail.append(el('a', { href: `#/${page.id}`, dataset: { page: page.id }, title: page.tip ?? page.title },
    el('span', { class: 'rail-icon' }, page.icon), el('span', {}, page.title)));
}

function route() {
  const id = (location.hash.replace(/^#\//, '') || 'home').split('/')[0];
  const page = PAGES.find((p) => p.id === id) ?? PAGES[0];
  if (currentPage === page) return;
  currentPage?.hide?.(ctx);
  view.setTool(null);
  currentPage = page;

  const full = page.layout === 'full';
  frameNode.classList.toggle('is-full', full);
  fullPage.hidden = !full;
  if (!mounted.has(page.id)) {
    const node = el('div', { class: full ? 'page-full' : 'page-dock' });
    (full ? fullPage : dock).append(node);
    page.mount(node, ctx);
    mounted.set(page.id, { node });
  }
  for (const [pid, entry] of mounted) entry.node.hidden = pid !== page.id;
  for (const link of rail.querySelectorAll('a')) link.classList.toggle('active', link.dataset.page === page.id);
  page.show?.(ctx);
}
window.addEventListener('hashchange', route);

const SHORTCUTS = [
  ['Ctrl+S', 'Save project'], ['Ctrl+Z / Ctrl+Y', 'Undo / redo'], ['Delete', 'Delete selection'], ['Ctrl+D', 'Duplicate selection'],
  ['1 / 2 / 3', 'Move / rotate / scale gizmo'], ['G', 'Toggle snapping'], ['F', 'Frame selection or play area'],
  ['Tab', 'Orbit / fly camera'], ['W A S D, Q E', 'Fly (hold right mouse to look, Shift = fast)'],
  ['Esc', 'Stop the current tool, then clear the selection'], ['H', 'This help'],
];
const help = document.getElementById('help');
function toggleHelp(force) {
  const show = force ?? help.hidden;
  help.hidden = !show;
  if (show && !help.childElementCount) {
    help.append(el('div', { class: 'modal-card' },
      el('h2', {}, 'Map Tool help'),
      el('p', {}, 'Import a CoD map, edit gameplay on top of it, then build an .xdmap package the dedicated server can host.'),
      el('ol', { class: 'steps' },
        el('li', {}, el('b', {}, 'Import'), ' - choose the map source pack and load a map.'),
        el('li', {}, el('b', {}, 'Gameplay'), ' - check spawns per team and mode, add objectives and kill/out-of-bounds volumes.'),
        el('li', {}, el('b', {}, 'Waypoints'), ' - generate the bot graph from collision, then tidy it.'),
        el('li', {}, el('b', {}, 'Collision / Materials'), ' - fix what blocks bullets and players, hide junk surfaces.'),
        el('li', {}, el('b', {}, 'Lighting'), ' - pick the time of day and look.'),
        el('li', {}, el('b', {}, 'Validate → Build'), ' - fix what the checklist flags, then build the package.')),
      el('table', { class: 'shortcuts' }, SHORTCUTS.map(([k, d]) => el('tr', {}, el('td', {}, el('kbd', {}, k)), el('td', {}, d)))),
      el('div', { class: 'button-row' }, el('button', { type: 'button', class: 'btn primary', onclick: () => toggleHelp(false) }, 'Close'))));
  }
}
document.getElementById('btn-help').addEventListener('click', () => toggleHelp());
help.addEventListener('click', (e) => { if (e.target === help) toggleHelp(false); });

window.addEventListener('keydown', (e) => {
  const typing = e.target instanceof HTMLInputElement || e.target instanceof HTMLTextAreaElement || e.target instanceof HTMLSelectElement;
  if (e.ctrlKey && e.code === 'KeyS') { e.preventDefault(); save(); return; }
  if (typing) return;
  if (e.ctrlKey && e.code === 'KeyZ') { e.preventDefault(); e.shiftKey ? redo() : undo(); return; }
  if (e.ctrlKey && e.code === 'KeyY') { e.preventDefault(); redo(); return; }
  if (e.ctrlKey && e.code === 'KeyD') { e.preventDefault(); inspector.duplicateSelected(); return; }
  if (e.ctrlKey || e.altKey) return;
  if (view.cameraMode === 'fly' && ['KeyW', 'KeyA', 'KeyS', 'KeyD', 'KeyQ', 'KeyE'].includes(e.code)) return;
  switch (e.code) {
    case 'Delete': inspector.removeSelected(); break;
    case 'Digit1': view.setGizmoMode('translate'); break;
    case 'Digit2': view.setGizmoMode('rotate'); break;
    case 'Digit3': view.setGizmoMode('scale'); break;
    case 'KeyG': setSnap(!toolbar.snap.classList.contains('on')); break;
    case 'KeyV': setGameView(!nativeView.enabled); break;
    case 'KeyF': frame(); break;
    case 'KeyH': toggleHelp(); break;
    case 'Tab': e.preventDefault(); view.setCameraMode(view.cameraMode === 'fly' ? 'orbit' : 'fly'); break;
    case 'Escape':
      if (!help.hidden) toggleHelp(false);
      else if (view.tool) view.setTool(null);
      else store.select(null);
      break;
    default: break;
  }
});

function confirmClose() {
  if (!store.dirty) {
    post('window.close');
    return;
  }
  const modal = document.getElementById('modal');
  clear(modal).append(el('div', { class: 'modal-card' },
    el('h2', {}, 'Unsaved changes'),
    el('p', {}, 'Save the project before closing?'),
    el('div', { class: 'button-row' },
      el('button', { type: 'button', class: 'btn primary', onclick: async () => { await save(); post('window.close'); } }, 'Save and close'),
      el('button', { type: 'button', class: 'btn danger', onclick: () => post('window.close') }, 'Close without saving'),
      el('button', { type: 'button', class: 'btn', onclick: () => { modal.hidden = true; } }, 'Cancel'))));
  modal.hidden = false;
}

setInterval(() => { if (store.dirty) store.save().then(() => setHint('Autosaved.')).catch(() => {}); }, 180000);

window.chrome?.webview?.addEventListener('message', (event) => {
  let message;
  try { message = JSON.parse(event.data); } catch { return; }
  if (message.event === 'logs') appendLogs(message.data);
});

window.__mapToolApp = { ctx, store, pages: PAGES, route };

route();
