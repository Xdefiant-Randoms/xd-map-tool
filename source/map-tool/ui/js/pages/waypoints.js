import { el, clear, section, hint, formatCount } from '../core/dom.js';
import { button, buttonRow, selectField } from '../ui/widgets.js';

const CELLS = [
  { value: 1.5, label: 'Dense (1.5 m)' },
  { value: 2, label: 'Normal (2 m)' },
  { value: 3, label: 'Sparse (3 m)' },
];

export default {
  id: 'waypoints',
  title: 'Waypoints',
  icon: '⋰',
  tip: 'Bot navigation graph',

  mount(node, ctx) {
    this.ctx = ctx;
    this.cell = 2;
    this.stats = el('dl', { class: 'stats' });
    this.generateButton = button('Generate from collision', () => this.generate(), { kind: 'primary' });
    node.append(
      el('h2', { class: 'dock-title' }, 'Bot waypoints'),
      hint('Bots walk between linked waypoints. Generate a graph from the walkable floors, then tidy it: link across gaps the generator missed, delete nodes in places bots should not go.'),
      section('Generate',
        selectField('Spacing', CELLS, this.cell, (v) => { this.cell = Number(v); }),
        buttonRow(this.generateButton),
        el('p', { class: 'small faint' }, 'Replaces the current graph (undo brings it back). Covers the spawn area plus 12 m, every storey.')),
      section('Edit',
        buttonRow(button('Add nodes (click)', () => this.startAdd()), button('Link nodes (click two)', () => this.startLink())),
        buttonRow(button('Remove unlinked', () => this.removeIsolated()), button('Clear all', () => this.clearAll(), { kind: 'danger' }))),
      section('Graph', this.stats));
    ctx.store.on(() => this.render());
  },

  show() {
    this.ctx.setLayer('waypoints', true);
    this.render();
  },

  hide() {
    this.ctx.view.setTool(null);
  },

  render() {
    clear(this.stats);
    const w = this.ctx.store.project?.waypoints;
    if (!w) return;
    const degree = new Map();
    for (const l of w.links) {
      degree.set(l.a, (degree.get(l.a) ?? 0) + 1);
      degree.set(l.b, (degree.get(l.b) ?? 0) + 1);
    }
    const isolated = w.nodes.filter((n) => !degree.get(n.id)).length;
    this.stats.append(
      el('dt', {}, 'Nodes'), el('dd', {}, formatCount(w.nodes.length)),
      el('dt', {}, 'Links'), el('dd', {}, formatCount(w.links.length)),
      el('dt', {}, 'Unlinked nodes'), el('dd', { class: isolated ? 'warn' : '' }, formatCount(isolated)));
  },

  async generate() {
    this.generateButton.disabled = true;
    this.ctx.setHint('Generating waypoints from collision…');
    try {
      const graph = await this.ctx.api('tool/waypoints/generate', { cell: this.cell });
      const base = this.ctx.store.newId();
      for (const _ of graph.nodes) this.ctx.store.newId();
      this.ctx.store.change('Generate waypoints', (p) => {
        p.waypoints.nodes = graph.nodes.map((n) => ({ id: base + n.id, p: n.p.map((v) => Math.round(v * 100) / 100) }));
        p.waypoints.links = graph.links.map((l) => ({ a: base + l.a, b: base + l.b, kind: l.kind ?? 0 }));
      });
      this.ctx.toast(`${graph.nodes.length} waypoints, ${graph.links.length} links`, 'ok');
      this.ctx.setHint('');
    } catch (error) {
      this.ctx.toast(error.message, 'error');
    } finally {
      this.generateButton.disabled = false;
    }
  },

  startAdd() {
    let previous = null;
    this.ctx.view.setTool({
      label: 'Add waypoints',
      hint: 'Click floors to add nodes; each new node links to the previous one.',
      onPick: (hit) => {
        const id = this.ctx.store.newId();
        const link = previous;
        this.ctx.store.change('Add waypoint', (p) => {
          p.waypoints.nodes.push({ id, p: hit.point.toArray().map((v) => Math.round(v * 100) / 100) });
          if (link !== null) p.waypoints.links.push({ a: link, b: id, kind: 0 });
        });
        previous = id;
      },
    });
  },

  startLink() {
    let first = null;
    const nearest = (point) => {
      let best = null;
      let bestDistance = 2.5;
      for (const n of this.ctx.store.project.waypoints.nodes) {
        const d = Math.hypot(n.p[0] - point.x, n.p[1] - point.y, n.p[2] - point.z);
        if (d < bestDistance) { bestDistance = d; best = n; }
      }
      return best;
    };
    this.ctx.view.setTool({
      label: 'Link waypoints',
      hint: 'Click near one node, then near another, to link them.',
      onPick: (hit) => {
        const node = nearest(hit.point);
        if (!node) {
          this.ctx.toast('No waypoint within 2.5 m of that click.', 'error');
          return;
        }
        if (first === null || first === node.id) {
          first = node.id;
          this.ctx.store.select({ kind: 'node', id: node.id });
          return;
        }
        const a = first;
        const b = node.id;
        this.ctx.store.change('Link waypoints', (p) => {
          if (!p.waypoints.links.some((l) => (l.a === a && l.b === b) || (l.a === b && l.b === a))) p.waypoints.links.push({ a, b, kind: 0 });
        });
        first = b;
        this.ctx.store.select({ kind: 'node', id: b });
      },
    });
  },

  removeIsolated() {
    this.ctx.store.change('Remove unlinked waypoints', (p) => {
      const linked = new Set(p.waypoints.links.flatMap((l) => [l.a, l.b]));
      p.waypoints.nodes = p.waypoints.nodes.filter((n) => linked.has(n.id));
    });
  },

  clearAll() {
    if (!window.confirm('Delete every waypoint and link?')) return;
    this.ctx.store.change('Clear waypoints', (p) => {
      p.waypoints.nodes = [];
      p.waypoints.links = [];
    });
  },
};
