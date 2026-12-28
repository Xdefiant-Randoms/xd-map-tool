import { el, clear, section, hint, formatCount } from '../core/dom.js';
import { button, buttonRow } from '../ui/widgets.js';

const OPTIONS = [
  { value: 'default', label: 'As imported' },
  { value: 'both', label: 'Blocks everything' },
  { value: 'players', label: 'Players only' },
  { value: 'bullets', label: 'Bullets only' },
  { value: 'none', label: 'No collision' },
];

const FLAG_TEXT = { 0: 'nothing', 1: 'bullets', 2: 'players', 3: 'everything' };

export default {
  id: 'collision',
  title: 'Collision',
  icon: '▦',
  tip: 'What blocks bullets and players',

  mount(node, ctx) {
    this.ctx = ctx;
    this.search = el('input', { type: 'search', placeholder: 'Filter surfaces…' });
    this.search.addEventListener('input', () => this.renderSources());
    this.sourceList = el('div', { class: 'list tall' });
    this.blockerList = el('div', { class: 'list' });
    node.append(
      el('h2', { class: 'dock-title' }, 'Collision'),
      hint('The overlay shows the server collision: red blocks everything, blue only players (player clip), amber only bullets.'),
      el('div', { class: 'legend' },
        el('span', {}, el('i', { style: { background: '#e2363f' } }), 'Everything'),
        el('span', {}, el('i', { style: { background: '#4ba3ff' } }), 'Players'),
        el('span', {}, el('i', { style: { background: '#f0b34a' } }), 'Bullets')),
      section('Blockers',
        el('p', { class: 'small faint' }, 'Invisible boxes that stop players and/or bullets - seal gaps, block exploits, close off out-of-bounds areas.'),
        buttonRow(button('Add blocker (click)', () => this.startBlocker(3), { kind: 'primary' }), button('Player-only', () => this.startBlocker(2))),
        this.blockerList),
      section('Surfaces', this.search, this.sourceList));
    ctx.store.on(() => { this.renderBlockers(); this.renderSources(); });
  },

  async show() {
    this.ctx.setLayer('collision', true);
    if (!this.sources && this.ctx.store.project) {
      try {
        this.sources = (await this.ctx.api('tool/collision/sources')).sources;
      } catch {
        this.sources = null;
      }
    }
    this.renderSources();
    this.renderBlockers();
  },

  hide() {
    this.ctx.setLayer('collision', false);
    this.ctx.view.setTool(null);
  },

  renderSources() {
    clear(this.sourceList);
    if (!this.sources) {
      this.sourceList.append(el('p', { class: 'faint' }, 'Load a map first.'));
      return;
    }
    const filter = this.search.value.toLowerCase();
    const overrides = this.ctx.store.project?.materials ?? {};
    for (const source of this.sources.filter((s) => s.name.toLowerCase().includes(filter))) {
      const current = overrides[source.name]?.collision ?? 'default';
      const select = el('select', {}, OPTIONS.map((o) => el('option', { value: o.value, selected: o.value === current }, o.label)));
      select.addEventListener('change', () => {
        this.ctx.store.change(`Collision of ${source.name}`, (p) => {
          p.materials ??= {};
          p.materials[source.name] ??= {};
          if (select.value === 'default') delete p.materials[source.name].collision;
          else p.materials[source.name].collision = select.value;
          if (!Object.keys(p.materials[source.name]).length) delete p.materials[source.name];
        });
      });
      this.sourceList.append(el('div', { class: `source-row${current !== 'default' ? ' overridden' : ''}` },
        el('div', {},
          el('div', { class: 'mono small', title: source.name }, source.name),
          el('div', { class: 'faint small' }, `${formatCount(source.triangles)} tris · imported: ${FLAG_TEXT[source.flags] ?? 'mixed'}`)),
        select));
    }
  },

  renderBlockers() {
    clear(this.blockerList);
    const blockers = this.ctx.store.project?.blockers ?? [];
    for (const b of blockers) {
      const row = el('button', { type: 'button', class: 'list-item' }, el('span', {}, `Blocker #${b.id}`), el('span', { class: 'faint small' }, FLAG_TEXT[b.flags & 3]));
      row.addEventListener('click', () => { this.ctx.store.select({ kind: 'blocker', id: b.id }); this.ctx.frame(); });
      this.blockerList.append(row);
    }
    if (!blockers.length) this.blockerList.append(el('p', { class: 'faint' }, 'No blockers yet.'));
  },

  startBlocker(flags) {
    this.ctx.view.setTool({
      label: 'Add blocker',
      hint: 'Click a floor or wall to drop a 2 × 3 × 2 m box there, then resize it with the Scale gizmo (3).',
      onPick: (hit) => {
        const id = this.ctx.store.newId();
        const p = hit.point.clone().addScaledVector(hit.normal, 0.01);
        this.ctx.store.change('Add blocker', (project) => {
          project.blockers.push({ id, flags, p: [p.x, p.y + 1.5, p.z].map((v) => Math.round(v * 100) / 100), size: [2, 3, 2], yaw: 0 });
        });
        this.ctx.store.select({ kind: 'blocker', id });
        this.ctx.view.setGizmoMode('scale');
      },
    });
  },
};
