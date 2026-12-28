import { api } from './api.js';

const MAX_UNDO = 120;
const SYNC_DELAY_MS = 350;

const listeners = new Set();
const selectionListeners = new Set();
let project = null;
let undoStack = [];
let redoStack = [];
let selection = null;
let dirty = false;
let syncTimer = 0;
let nextIdHint = 1;
let syncChain = Promise.resolve();

function pushProject(snapshot) {
  syncChain = syncChain.catch(() => {}).then(() => api('project', snapshot));
  return syncChain;
}

function emit(reason) {
  for (const fn of listeners) fn(project, reason);
}

function scheduleSync() {
  clearTimeout(syncTimer);
  syncTimer = setTimeout(() => {
    pushProject(structuredClone(project)).catch((error) => console.warn('project sync failed', error));
  }, SYNC_DELAY_MS);
}

function maxId(list) {
  let max = 0;
  for (const item of list ?? []) max = Math.max(max, item.id ?? 0);
  return max;
}

export const store = {
  get project() { return project; },
  get selection() { return selection; },
  get dirty() { return dirty; },
  get canUndo() { return undoStack.length > 0; },
  get canRedo() { return redoStack.length > 0; },
  get undoLabel() { return undoStack.at(-1)?.label ?? ''; },
  get redoLabel() { return redoStack.at(-1)?.label ?? ''; },

  async load() {
    project = await api('project');
    undoStack = [];
    redoStack = [];
    dirty = false;
    selection = null;
    nextIdHint = 1 + Math.max(maxId(project.spawns), maxId(project.objectives), maxId(project.volumes),
      maxId(project.blockers), maxId(project.waypoints?.nodes), maxId(project.placed),
      maxId(project.zombies?.spawners), maxId(project.zombies?.zones));
    emit('load');
    for (const fn of selectionListeners) fn(selection);
    return project;
  },

  change(label, mutate) {
    if (!project) return;
    const before = structuredClone(project);
    const draft = structuredClone(project);
    mutate(draft);
    undoStack.push({ label, state: before });
    if (undoStack.length > MAX_UNDO) undoStack.shift();
    redoStack = [];
    project = draft;
    dirty = true;
    scheduleSync();
    emit('change');
  },

  undo() {
    const step = undoStack.pop();
    if (!step) return null;
    redoStack.push({ label: step.label, state: project });
    project = step.state;
    dirty = true;
    scheduleSync();
    emit('undo');
    return step.label;
  },

  redo() {
    const step = redoStack.pop();
    if (!step) return null;
    undoStack.push({ label: step.label, state: project });
    project = step.state;
    dirty = true;
    scheduleSync();
    emit('redo');
    return step.label;
  },

  async flush() {
    clearTimeout(syncTimer);
    await pushProject(structuredClone(project));
  },

  async save() {
    await this.flush();
    const result = await api('project/save', {});
    dirty = false;
    emit('save');
    return result;
  },

  newId() {
    return nextIdHint++;
  },

  on(fn) {
    listeners.add(fn);
    return () => listeners.delete(fn);
  },

  select(next) {
    const same = (a, b) => (a && b ? a.kind === b.kind && a.id === b.id : a === b);
    if (same(selection, next)) return;
    selection = next;
    for (const fn of selectionListeners) fn(selection);
  },

  onSelect(fn) {
    selectionListeners.add(fn);
    return () => selectionListeners.delete(fn);
  },
};

export const COLLECTIONS = {
  spawn: (p) => p.spawns,
  objective: (p) => p.objectives,
  volume: (p) => p.volumes,
  blocker: (p) => p.blockers,
  node: (p) => p.waypoints.nodes,
  placed: (p) => p.placed,
  zspawner: (p) => p.zombies?.spawners,
  zzone: (p) => p.zombies?.zones,
};

export function findEntity(p, sel) {
  if (!p || !sel) return null;
  return COLLECTIONS[sel.kind]?.(p)?.find((item) => item.id === sel.id) ?? null;
}
