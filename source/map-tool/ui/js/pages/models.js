import { el, clear, section, hint } from '../core/dom.js';
import { button, buttonRow } from '../ui/widgets.js';

export default {
  id: 'models',
  title: 'Models',
  icon: '❖',
  tip: 'Model library and placed models',

  mount(node, ctx) {
    this.ctx = ctx;
    this.search = el('input', { type: 'search', placeholder: 'Search models…' });
    this.search.addEventListener('input', () => this.renderLibrary());
    this.library = el('div', { class: 'list tall' });
    this.placed = el('div', { class: 'list' });
    this.selected = null;
    node.append(
      el('h2', { class: 'dock-title' }, 'Models'),
      hint('Pick a model and place it in front of the camera, or click "Place by clicking" and click in the viewport. Move it with the gizmo.'),
      section('Library', this.search, this.library,
        buttonRow(
          button('Place in view', () => this.placeAtView(), { kind: 'primary' }),
          button('Place by clicking', () => this.startPlacing()))),
      section('Placed models', this.placed),
      section('Import models',
        el('p', { class: 'small faint' }, 'Cast (.cast from Saluki, Greyhound, Hunter), glTF and OBJ import are being added next. CoD4 xmodels from the pack are available above.')));
    ctx.store.on(() => this.renderPlaced());
  },

  async show() {
    if (!this.models && this.ctx.store.project) {
      try {
        this.models = (await this.ctx.api('tool/models/library')).models;
      } catch {
        this.models = null;
      }
    }
    this.renderLibrary();
    this.renderPlaced();
  },

  hide() {
    this.ctx.view.setTool(null);
  },

  renderLibrary() {
    clear(this.library);
    if (!this.models) {
      this.library.append(el('p', { class: 'faint' }, 'Load a map first.'));
      return;
    }
    const filter = this.search.value.toLowerCase();
    const shown = this.models.filter((m) => m.name.toLowerCase().includes(filter)).slice(0, 400);
    for (const model of shown) {
      const item = el('button', { type: 'button', class: `list-item${model.name === this.selected ? ' selected' : ''}` },
        el('span', { class: 'mono' }, model.name), el('span', { class: 'badge' }, model.uses ? `${model.uses}×` : 'unused'));
      item.addEventListener('click', () => { this.selected = model.name; this.renderLibrary(); });
      item.addEventListener('dblclick', () => { this.selected = model.name; this.placeAtView(); });
      this.library.append(item);
    }
    if (!shown.length) this.library.append(el('p', { class: 'faint' }, 'No models match.'));
  },

  renderPlaced() {
    clear(this.placed);
    const placed = this.ctx.store.project?.placed ?? [];
    for (const item of placed) {
      const row = el('button', { type: 'button', class: 'list-item' }, el('span', { class: 'mono' }, item.model), el('span', { class: 'faint small' }, `#${item.id}`));
      row.addEventListener('click', () => { this.ctx.store.select({ kind: 'placed', id: item.id }); this.ctx.frame(); });
      this.placed.append(row);
    }
    if (!placed.length) this.placed.append(el('p', { class: 'faint' }, 'Nothing placed yet.'));
  },

  place(point) {
    if (!this.selected) {
      this.ctx.toast('Pick a model in the library first.', 'error');
      return;
    }
    const id = this.ctx.store.newId();
    const model = this.selected;
    this.ctx.store.change(`Place ${model}`, (p) => {
      p.placed ??= [];
      p.placed.push({ id, model, p: point.toArray().map((v) => Math.round(v * 100) / 100), rot: [0, 0, 0], scale: 1 });
    });
    this.ctx.store.select({ kind: 'placed', id });
  },

  placeAtView() {
    this.place(this.ctx.view.placementPoint());
  },

  startPlacing() {
    this.ctx.view.setTool({
      label: 'Place model',
      hint: `Click where ${this.selected ?? 'the model'} should go.`,
      onPick: (hit) => this.place(hit.point),
    });
  },
};
