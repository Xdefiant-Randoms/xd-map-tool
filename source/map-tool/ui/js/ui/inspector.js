import { el, clear, toast } from '../core/dom.js';
import { store, findEntity, COLLECTIONS } from '../core/store.js';
import { MODES, TEAMS, OBJECTIVE_KINDS, VOLUME_KINDS } from '../core/modes.js';
import { api } from '../core/api.js';
import { numberField, vec3Field, textField, selectField, toggleField, chipsField, button, buttonRow } from './widgets.js';

const TITLES = { zspawner: 'Zombie spawner', zzone: 'Zombies zone', spawn: 'Spawn', objective: 'Objective', volume: 'Volume', blocker: 'Collision blocker', node: 'Waypoint', placed: 'Placed model' };

export function createInspector(host) {
  const body = el('div', { class: 'inspector-body' });
  host.append(el('header', { class: 'inspector-head' }, 'Properties'), body);

  function edit(label, fn) {
    const sel = store.selection;
    store.change(label, (p) => {
      const item = findEntity(p, sel);
      if (item) fn(item, p);
    });
  }

  function removeSelected() {
    const sel = store.selection;
    if (!sel) return;
    store.change(`Delete ${TITLES[sel.kind]?.toLowerCase() ?? sel.kind}`, (p) => {
      const list = COLLECTIONS[sel.kind]?.(p);
      const index = list?.findIndex((item) => item.id === sel.id) ?? -1;
      if (index >= 0) list.splice(index, 1);
      if (sel.kind === 'node') p.waypoints.links = p.waypoints.links.filter((l) => l.a !== sel.id && l.b !== sel.id);
    });
    store.select(null);
  }

  function duplicateSelected() {
    const sel = store.selection;
    const item = findEntity(store.project, sel);
    if (!item || sel.kind === 'node') return;
    const id = store.newId();
    store.change(`Duplicate ${TITLES[sel.kind]?.toLowerCase()}`, (p) => {
      const copy = structuredClone(item);
      copy.id = id;
      copy.p = [copy.p[0] + 1, copy.p[1], copy.p[2] + 1];
      COLLECTIONS[sel.kind](p).push(copy);
    });
    store.select({ kind: sel.kind, id });
  }

  async function snapSelected() {
    const sel = store.selection;
    const item = findEntity(store.project, sel);
    if (!item) return;
    const result = await api('tool/snap', { points: [item.p] });
    const point = result.points?.[0];
    if (!point) {
      toast('No floor below this point.', 'error');
      return;
    }
    edit('Snap to ground', (target) => { target.p = point; });
  }

  function render() {
    clear(body);
    const sel = store.selection;
    const item = findEntity(store.project, sel);
    if (!item) {
      body.append(el('div', { class: 'inspector-empty' },
        el('p', {}, 'Nothing selected.'),
        el('p', { class: 'faint' }, 'Click a spawn, objective, volume, blocker, waypoint or placed model in the viewport to edit it here.')));
      return;
    }
    const fields = [];
    fields.push(el('h3', { class: 'inspector-title' }, TITLES[sel.kind] ?? sel.kind, el('span', { class: 'faint mono' }, ` #${item.id}`)));

    if (sel.kind === 'zspawner') {
      fields.push(selectField('Zone', [{ value: 0, label: 'Any zone' }, ...(store.project.zombies?.zones ?? []).map((zone) => ({ value: zone.id, label: zone.name }))], item.zone ?? 0, (v) => edit('Set spawner zone', (s) => { s.zone = Number(v); })));
      fields.push(numberField('Facing', item.yaw ?? 0, (v) => edit('Rotate spawner', (s) => { s.yaw = v; }), { step: 5 }));
    } else if (sel.kind === 'zzone') {
      fields.push(textField('Name', item.name, (v) => edit('Rename zone', (s) => { s.name = v; })));
      fields.push(toggleField('Initially active', item.active, (v) => edit('Toggle zone', (s) => { s.active = v; })));
    } else if (sel.kind === 'spawn') {
      fields.push(selectField('Team', TEAMS.map((t) => ({ value: t.id, label: t.label })), item.team ?? 0, (v) => edit('Change spawn team', (s) => { s.team = v; })));
      fields.push(chipsField('Modes', MODES, item.modes ?? 0, (v) => edit('Change spawn modes', (s) => { s.modes = v; }), { tip: 'Which game modes may use this spawn' }));
      fields.push(toggleField('Round start', item.start, (v) => edit('Toggle start spawn', (s) => { s.start = v; }), { tip: 'Used for the first spawn of a round/match' }));
      fields.push(numberField('Facing', item.yaw ?? 0, (v) => edit('Rotate spawn', (s) => { s.yaw = v; }), { step: 5, unit: '°' }));
      if (item.source) fields.push(el('p', { class: 'faint small' }, `From source: ${item.source}`));
    } else if (sel.kind === 'objective') {
      fields.push(selectField('Kind', OBJECTIVE_KINDS.map((k) => ({ value: k.id, label: k.label })), item.kind, (v) => edit('Change objective kind', (o) => { o.kind = v; })));
      fields.push(textField('Label', item.label, (v) => edit('Rename objective', (o) => { o.label = v; }), { placeholder: 'A, B, Flag...' }));
      fields.push(numberField('Radius', item.radius ?? 4, (v) => edit('Resize objective', (o) => { o.radius = v; }), { step: 0.5, min: 0.5, unit: 'm' }));
    } else if (sel.kind === 'volume') {
      fields.push(selectField('Kind', VOLUME_KINDS.map((k) => ({ value: k.id, label: k.label })), item.kind, (v) => edit('Change volume kind', (o) => { o.kind = v; })));
    } else if (sel.kind === 'blocker') {
      fields.push(toggleField('Blocks bullets', item.flags & 1, (v) => edit('Change blocker', (b) => { b.flags = (b.flags & ~1) | (v ? 1 : 0); })));
      fields.push(toggleField('Blocks players', item.flags & 2, (v) => edit('Change blocker', (b) => { b.flags = (b.flags & ~2) | (v ? 2 : 0); })));
    } else if (sel.kind === 'node') {
      const links = store.project.waypoints.links.filter((l) => l.a === item.id || l.b === item.id).length;
      fields.push(el('p', { class: 'faint' }, `${links} link(s)`));
    } else if (sel.kind === 'placed') {
      fields.push(el('p', { class: 'mono small' }, item.model));
      fields.push(vec3Field('Rotation', item.rot ?? [0, 0, 0], (v) => edit('Rotate model', (m) => { m.rot = v; }), { step: 5 }));
      fields.push(numberField('Scale', item.scale ?? 1, (v) => edit('Scale model', (m) => { m.scale = v; }), { step: 0.05, min: 0.01 }));
    }

    fields.push(vec3Field('Position', item.p, (v) => edit('Move', (o) => { o.p = v; }), { tip: 'Metres, map-local (Y is up)' }));
    if (sel.kind === 'volume' || sel.kind === 'blocker' || sel.kind === 'zzone') {
      fields.push(vec3Field('Size', item.size ?? [1, 1, 1], (v) => edit('Resize', (o) => { o.size = v.map((x) => Math.max(0.1, x)); })));
      fields.push(numberField('Yaw', item.yaw ?? 0, (v) => edit('Rotate', (o) => { o.yaw = v; }), { step: 5, unit: '°' }));
    }

    fields.push(buttonRow(
      button('Snap to ground', snapSelected, { tip: 'Drop onto the first floor below' }),
      sel.kind !== 'node' ? button('Duplicate', duplicateSelected, { tip: 'Ctrl+D' }) : null,
      button('Delete', removeSelected, { kind: 'danger', tip: 'Delete key' }),
    ));
    body.append(...fields);
  }

  store.onSelect(render);
  store.on(() => render());
  render();
  return { render, removeSelected, duplicateSelected };
}
