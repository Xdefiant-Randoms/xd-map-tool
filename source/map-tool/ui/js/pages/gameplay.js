import { el, clear, section, hint } from '../core/dom.js';
import { MODES, TEAMS, OBJECTIVE_KINDS, VOLUME_KINDS, modeLabels } from '../core/modes.js';
import { button, buttonRow, selectField } from '../ui/widgets.js';

export default {
  id: 'gameplay',
  title: 'Gameplay',
  icon: '⚑',
  tip: 'Spawns, objectives and volumes',
  separator: true,

  mount(node, ctx) {
    this.ctx = ctx;
    this.filter = 0;
    this.newTeam = 1;
    this.newModes = 2;
    this.newObjective = 'dom_a';
    this.newVolume = 'kill';
    this.summary = el('div', { class: 'team-summary' });
    this.spawnList = el('div', { class: 'list tall' });
    this.objectiveList = el('div', { class: 'list' });
    this.volumeList = el('div', { class: 'list' });

    const filterSelect = selectField('Show spawns for', [{ value: 0, label: 'All modes' }, ...MODES.map((m) => ({ value: m.bit, label: m.name }))], 0, (v) => {
      this.filter = Number(v);
      ctx.layer.setModeFilter(this.filter);
      this.render();
    });

    node.append(
      el('h2', { class: 'dock-title' }, 'Gameplay'),
      hint('Spawns came over from the CoD map. Aim for at least 6 per team in every mode you want to support.'),
      section('Spawns',
        filterSelect,
        this.summary,
        selectField('New spawn team', TEAMS.map((t) => ({ value: t.id, label: t.label })), this.newTeam, (v) => { this.newTeam = Number(v); }),
        selectField('New spawn modes', MODES.map((m) => ({ value: m.bit, label: m.name })), this.newModes, (v) => { this.newModes = Number(v); }),
        buttonRow(button('Add spawns (click)', () => this.startSpawns(), { kind: 'primary' }), button('Re-import from CoD map', () => this.reimport())),
        this.spawnList),
      section('Objectives',
        selectField('Kind', OBJECTIVE_KINDS.map((k) => ({ value: k.id, label: k.label })), this.newObjective, (v) => { this.newObjective = v; }),
        buttonRow(button('Place objective (click)', () => this.startObjective(), { kind: 'primary' })),
        this.objectiveList),
      section('Volumes',
        selectField('Kind', VOLUME_KINDS.map((k) => ({ value: k.id, label: k.label })), this.newVolume, (v) => { this.newVolume = v; }),
        buttonRow(button('Place volume (click)', () => this.startVolume(), { kind: 'primary' })),
        el('p', { class: 'small faint' }, 'Kill volumes kill instantly (pits, roofs you should not stand on). Out-of-bounds starts a 10 s countdown. Water is visual only on the server.'),
        this.volumeList));
    ctx.store.on(() => this.render());
  },

  show() {
    this.ctx.setLayer('gameplay', true);
    this.ctx.layer.setModeFilter(this.filter);
    this.render();
  },

  hide() {
    this.ctx.layer.setModeFilter(0);
    this.ctx.view.setTool(null);
  },

  render() {
    const p = this.ctx.store.project;
    clear(this.summary);
    clear(this.spawnList);
    clear(this.objectiveList);
    clear(this.volumeList);
    if (!p) {
      this.spawnList.append(el('p', { class: 'faint' }, 'Load a map first.'));
      return;
    }
    const spawns = p.spawns.filter((s) => !this.filter || (s.modes & this.filter));
    for (const team of TEAMS) {
      const count = spawns.filter((s) => (s.team ?? 0) === team.id).length;
      this.summary.append(el('span', { class: `team-pill${count < 4 && team.id ? ' low' : ''}`, style: { borderColor: `#${team.colour.toString(16).padStart(6, '0')}` } }, `${team.label}: ${count}`));
    }
    for (const s of spawns) {
      const team = TEAMS.find((t) => t.id === (s.team ?? 0));
      const row = el('button', { type: 'button', class: `list-item${this.ctx.store.selection?.kind === 'spawn' && this.ctx.store.selection.id === s.id ? ' selected' : ''}` },
        el('span', { class: 'dot', style: { background: `#${team.colour.toString(16).padStart(6, '0')}` } }),
        el('span', {}, `#${s.id} ${team.label}${s.start ? ' · start' : ''}`),
        el('span', { class: 'faint small' }, modeLabels(s.modes ?? 0).join(' ')));
      row.addEventListener('click', () => { this.ctx.store.select({ kind: 'spawn', id: s.id }); this.ctx.frame(); });
      this.spawnList.append(row);
    }
    if (!spawns.length) this.spawnList.append(el('p', { class: 'faint' }, 'No spawns for this filter.'));

    for (const o of p.objectives) {
      const kind = OBJECTIVE_KINDS.find((k) => k.id === o.kind);
      const row = el('button', { type: 'button', class: 'list-item' }, el('span', {}, o.label || kind?.label || o.kind), el('span', { class: 'faint small' }, `${o.radius ?? kind?.radius} m`));
      row.addEventListener('click', () => { this.ctx.store.select({ kind: 'objective', id: o.id }); this.ctx.frame(); });
      this.objectiveList.append(row);
    }
    if (!p.objectives.length) this.objectiveList.append(el('p', { class: 'faint' }, 'None placed.'));

    for (const v of p.volumes) {
      const kind = VOLUME_KINDS.find((k) => k.id === v.kind);
      const row = el('button', { type: 'button', class: 'list-item' }, el('span', {}, kind?.label ?? v.kind), el('span', { class: 'faint small' }, (v.size ?? []).map((n) => n.toFixed(0)).join('×')));
      row.addEventListener('click', () => { this.ctx.store.select({ kind: 'volume', id: v.id }); this.ctx.frame(); });
      this.volumeList.append(row);
    }
    if (!p.volumes.length) this.volumeList.append(el('p', { class: 'faint' }, 'None placed.'));
  },

  startSpawns() {
    this.ctx.view.setTool({
      label: 'Add spawns',
      hint: 'Click the floor to add a spawn; keep clicking to add more. Rotate with the gizmo (2).',
      onPick: (hit) => {
        const id = this.ctx.store.newId();
        const team = this.newTeam;
        const modes = this.newModes;
        this.ctx.store.change('Add spawn', (p) => {
          p.spawns.push({ id, team, modes, start: false, p: hit.point.toArray().map((v) => Math.round(v * 100) / 100), yaw: 0 });
        });
        this.ctx.store.select({ kind: 'spawn', id });
      },
    });
  },

  startObjective() {
    const kind = OBJECTIVE_KINDS.find((k) => k.id === this.newObjective);
    this.ctx.view.setTool({
      label: `Place ${kind.label}`,
      hint: 'Click the floor where the objective goes.',
      onPick: (hit) => {
        const id = this.ctx.store.newId();
        this.ctx.store.change(`Place ${kind.label}`, (p) => {
          p.objectives.push({ id, kind: kind.id, label: kind.label.split(' ').pop(), p: hit.point.toArray().map((v) => Math.round(v * 100) / 100), radius: kind.radius });
        });
        this.ctx.store.select({ kind: 'objective', id });
        this.ctx.view.setTool(null);
      },
    });
  },

  startVolume() {
    const kind = VOLUME_KINDS.find((k) => k.id === this.newVolume);
    this.ctx.view.setTool({
      label: `Place ${kind.label}`,
      hint: 'Click to drop a 10 × 4 × 10 m volume, then size it with the Scale gizmo (3).',
      onPick: (hit) => {
        const id = this.ctx.store.newId();
        this.ctx.store.change(`Place ${kind.label}`, (p) => {
          p.volumes.push({ id, kind: kind.id, p: [hit.point.x, hit.point.y + 2, hit.point.z].map((v) => Math.round(v * 100) / 100), size: [10, 4, 10], yaw: 0 });
        });
        this.ctx.store.select({ kind: 'volume', id });
        this.ctx.view.setGizmoMode('scale');
        this.ctx.view.setTool(null);
      },
    });
  },

  async reimport() {
    if (!window.confirm('Replace every spawn with the spawns from the CoD map?')) return;
    const markers = (await this.ctx.api('tool/scene/markers')).markers;
    const teamFor = (c) => (/allies|attacker/.test(c) ? 1 : /axis|defender/.test(c) ? 2 : 0);
    const modesFor = (c) => (c.includes('_tdm_') ? 2 : c.includes('_dm_') ? 1 : c.includes('_dom_') ? 4 : c.includes('_ctf_') ? 32 : /_sab_|_sd_/.test(c) ? 64 : 2);
    this.ctx.store.change('Re-import spawns', (p) => {
      p.spawns = markers.filter((m) => m.classname.startsWith('mp_') && m.classname.includes('spawn')).map((m) => ({
        id: this.ctx.store.newId(), team: teamFor(m.classname), modes: modesFor(m.classname), start: m.classname.includes('_start'),
        p: m.p.map((v) => Math.round(v * 1000) / 1000), yaw: m.yaw ?? 0, source: m.classname,
      }));
    });
  },
};
