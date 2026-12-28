import { clear, el, plural, toast } from '../ui.js';
import { MAX_FILE_BYTES, TOOLS } from './world_edit.js';

const STATUS_TEXT = { walk: 'bots walk it', special: 'mantle/vault/drop: bots skip it', steep: 'too steep: bots skip it', outside: 'cut off from the main graph: bots skip it' };

const round = (value, digits = 2) => Number(value.toFixed(digits));

function numberField(label, value, onValue, { step = 0.1, min, max } = {}) {
  const input = el('input', { type: 'number', step, value: round(value), min, max });
  input.addEventListener('change', () => {
    const next = Number(input.value);
    if (Number.isFinite(next)) onValue(next);
  });
  return el('label', { class: 'world-field' }, el('span', {}, label), input);
}

function shapeProperties(editor, shape) {
  const update = (patch) => editor.updateShape(shape.id, patch);
  const flag = (bit, text) => {
    const input = el('input', { type: 'checkbox', checked: (shape.flags & bit) !== 0 });
    input.addEventListener('change', () => {
      const flags = input.checked ? shape.flags | bit : shape.flags & ~bit;
      if (flags) update({ flags });
      else { input.checked = true; toast('A shape has to block bullets, players or both.', 'bad'); }
    });
    return el('label', { class: 'switch' }, input, text);
  };
  const kind = el('select', { 'aria-label': 'Shape kind' },
    el('option', { value: 'solid', selected: shape.kind === 'solid' }, 'Solid (adds collision)'),
    el('option', { value: 'eraser', selected: shape.kind === 'eraser' }, 'Eraser (removes baked collision)'));
  kind.addEventListener('change', () => update({ kind: kind.value }));
  const base = shape.c[1] - shape.h[1];
  return el('div', { class: 'world-props' },
    kind,
    el('div', { class: 'world-flags' }, el('small', {}, shape.kind === 'eraser' ? 'Stops blocking' : 'Blocks'), flag(1, 'Bullets'), flag(2, 'Players')),
    el('div', { class: 'world-grid3' },
      numberField('X', shape.c[0], (v) => update({ c: [v, shape.c[1], shape.c[2]] })),
      numberField('Base Y', base, (v) => update({ c: [shape.c[0], v + shape.h[1], shape.c[2]] })),
      numberField('Z', shape.c[2], (v) => update({ c: [shape.c[0], shape.c[1], v] })),
      numberField('Width', shape.h[0] * 2, (v) => update({ h: [Math.max(0.01, v / 2), shape.h[1], shape.h[2]] }), { min: 0.02 }),
      numberField('Height', shape.h[1] * 2, (v) => update({ h: [shape.h[0], Math.max(0.01, v / 2), shape.h[2]], c: [shape.c[0], base + Math.max(0.01, v / 2), shape.c[2]] }), { min: 0.02 }),
      numberField('Depth', shape.h[2] * 2, (v) => update({ h: [shape.h[0], shape.h[1], Math.max(0.01, v / 2)] }), { min: 0.02 })),
    numberField('Turn (degrees)', (shape.yaw * 180) / Math.PI, (v) => update({ yaw: (v * Math.PI) / 180 }), { step: 1 }),
    el('div', { class: 'world-actions' },
      el('button', { class: 'btn small', type: 'button', disabled: !editor.geo, title: 'Stand the shape on the collision under its centre',
        onclick: () => {
          const ground = editor.geo?.heightAt(shape.c[0], shape.c[2], base + 0.5);
          if (ground === null || ground === undefined) { toast('No collision under this shape.', 'bad'); return; }
          update({ c: [shape.c[0], ground + (shape.kind === 'eraser' ? shape.h[1] - 1.5 : shape.h[1]), shape.c[2]] });
        } }, 'Drop to ground'),
      el('button', { class: 'btn small danger', type: 'button', onclick: () => editor.deleteSelection() }, 'Delete')));
}

function routeProperties(editor, route) {
  const edited = route.source === 'edited';
  const rows = [el('p', { class: 'world-note' }, `${edited ? 'Edited' : 'Game'} route · ${plural(route.p.length, 'point')} · ${STATUS_TEXT[route.status] || route.status}`)];
  if (edited) {
    const twoWay = el('input', { type: 'checkbox', checked: route.twoWay });
    twoWay.addEventListener('change', () => editor.updateRoute(route.id, { twoWay: twoWay.checked }));
    rows.push(el('label', { class: 'switch' }, twoWay, 'Two-way (bots walk it both ways)'));
  }
  rows.push(el('div', { class: 'world-actions' },
    edited ? el('button', { class: 'btn small', type: 'button', onclick: () => editor.reverseRoute(route.id) }, 'Reverse') : null,
    el('button', { class: 'btn small danger', type: 'button', onclick: () => editor.deleteSelection() }, edited ? 'Delete' : 'Remove from game')));
  if (!edited) rows.push(el('p', { class: 'world-note faint' }, 'Drag one of its points to turn it into an edited route.'));
  return el('div', { class: 'world-props' }, rows);
}

function waypointProperties(editor, w) {
  return el('div', { class: 'world-props' },
    el('p', { class: 'world-note' }, `${w.added ? 'New' : 'Game'} waypoint · ${plural(w.used, 'route')}${w.inGraph ? '' : ' · not in the bot graph'}`),
    el('p', { class: 'world-note faint mono' }, `${w.p.map((v) => v.toFixed(1)).join(', ')}`),
    el('div', { class: 'world-actions' },
      w.edited && !w.added ? el('button', { class: 'btn small', type: 'button', onclick: () => editor.deleteSelection() }, 'Reset position') : null,
      w.added ? el('button', { class: 'btn small danger', type: 'button', disabled: w.used > 0, onclick: () => editor.deleteSelection() }, 'Delete') : null));
}

function summaryText(mode, stats) {
  if (mode === 'collision') return plural(stats.shapes, 'shape');
  return [
    plural(stats.edited, 'edited route'),
    stats.removed ? `${plural(stats.removed, 'game route')} removed` : null,
    `bot graph ${plural(stats.nodes, 'waypoint')}`,
    stats.steep + stats.outside ? `${stats.steep + stats.outside} routes unusable` : null,
    stats.unresolved ? `${stats.unresolved} routes name a missing waypoint` : null,
  ].filter(Boolean).join(' · ');
}

export function drawEditPanel(host, { editor, ready, geoLoading, onSave, onRevert }) {
  if (!editor || !ready) {
    clear(host, el('p', { class: 'faint world-note' }, editor ? 'Loading saved edits…' : 'Pick a map.'));
    return;
  }
  const mode = editor.mode;
  if (!mode) {
    clear(host, el('p', { class: 'world-note bad' }, editor.status || 'Saved edits could not be read.'));
    return;
  }
  const tools = TOOLS[mode];
  const parts = [el('div', { class: 'world-tools', role: 'group', 'aria-label': 'Tool' },
    tools.map((t) => el('button', { type: 'button', class: 'btn small', 'aria-pressed': String(editor.tool === t.id), onclick: () => editor.setTool(t.id) }, t.label)))];
  parts.push(el('p', { class: 'world-note faint' }, tools.find((t) => t.id === editor.tool)?.hint));
  if (!editor.geo) parts.push(el('p', { class: 'world-note' }, geoLoading ? 'Loading collision for ground heights…' : 'Collision is not loaded: points use the reference height.'));
  const shape = editor.selectedShape();
  const route = editor.selectedRoute();
  const waypoint = editor.selectedWaypoint();
  if (shape) parts.push(shapeProperties(editor, shape));
  else if (route) parts.push(routeProperties(editor, route));
  else if (waypoint) parts.push(waypointProperties(editor, waypoint));
  const stats = editor.derived.stats;
  const dirty = editor.dirty();
  const over = editor.size() > MAX_FILE_BYTES;
  parts.push(el('p', { class: 'world-note' }, summaryText(mode, stats)));
  if (mode === 'routes' && stats.removed) {
    parts.push(el('button', { class: 'btn small quiet', type: 'button', onclick: () => editor.restoreAllRemoved() }, 'Restore removed game routes'));
  }
  parts.push(el('div', { class: 'world-actions' },
    el('button', { class: 'btn small', type: 'button', disabled: !editor.canUndo(), onclick: () => editor.undo(), title: 'Ctrl+Z' }, 'Undo'),
    el('button', { class: 'btn small', type: 'button', disabled: !editor.canRedo(), onclick: () => editor.redo(), title: 'Ctrl+Y' }, 'Redo'),
    el('button', { class: 'btn small primary', type: 'button', disabled: !dirty || over, onclick: onSave }, dirty ? 'Save to server' : 'Saved'),
    el('button', { class: 'btn small quiet', type: 'button', disabled: !dirty, onclick: onRevert }, 'Revert')));
  if (over) parts.push(el('p', { class: 'world-note bad' }, 'Too large to save in one request (64 KiB per file).'));
  if (editor.status) parts.push(el('p', { class: 'world-note bad' }, editor.status));
  clear(host, parts);
}
