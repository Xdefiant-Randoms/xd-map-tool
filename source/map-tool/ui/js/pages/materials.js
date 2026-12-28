import { el, clear, section, hint } from '../core/dom.js';
import { thumbnail } from '../view/thumbnails.js';

const COLLISION_OPTIONS = [
  { value: 'default', label: 'As imported' },
  { value: 'both', label: 'Blocks everything' },
  { value: 'players', label: 'Players only' },
  { value: 'bullets', label: 'Bullets only' },
  { value: 'none', label: 'No collision' },
];

const BLEND_LABEL = { opaque: 'Opaque', alphaTest: 'Cut-out', blend: 'Blended', multiply: 'Decal (multiply)', add: 'Glow (additive)' };

export default {
  id: 'materials',
  title: 'Materials',
  icon: '◧',
  tip: 'Preview and override materials',

  mount(node, ctx) {
    this.ctx = ctx;
    this.search = el('input', { type: 'search', placeholder: 'Filter materials…' });
    this.onlyMissing = el('input', { type: 'checkbox' });
    this.list = el('div', { class: 'material-list' });
    this.search.addEventListener('input', () => this.render());
    this.onlyMissing.addEventListener('change', () => this.render());
    node.append(
      el('h2', { class: 'dock-title' }, 'Materials'),
      hint('Every surface material in the map. Hide junk surfaces or change what a material collides with. Hidden materials are also left out of the build.'),
      el('div', { class: 'filter-row' }, this.search, el('label', { class: 'small' }, this.onlyMissing, ' only missing')),
      this.list);
    ctx.store.on((p, reason) => { if (reason === 'load' || reason === 'undo' || reason === 'redo') this.render(); });
  },

  async show() {
    if (!this.info && this.ctx.store.project) {
      try {
        this.info = await this.ctx.api('tool/scene/materials');
      } catch {
        this.info = null;
      }
    }
    this.render();
  },

  render() {
    clear(this.list);
    if (!this.info || !this.ctx.store.project) {
      this.list.append(el('p', { class: 'faint' }, 'Load a map first.'));
      return;
    }
    const filter = this.search.value.toLowerCase();
    const overrides = this.ctx.store.project.materials ?? {};
    const names = Object.keys(this.info).filter((n) => !n.startsWith('$') && n.toLowerCase().includes(filter)
      && (!this.onlyMissing.checked || !this.info[n].found)).sort();
    for (const name of names) {
      const meta = this.info[name];
      const o = overrides[name] ?? {};
      const img = el('div', { class: 'thumb' });
      thumbnail(meta.hasImage ? meta.colorMap : null).then((url) => {
        if (url) img.style.backgroundImage = `url(${url})`;
        else img.classList.add('none');
      });
      const hide = el('input', { type: 'checkbox', checked: !!o.hidden });
      hide.addEventListener('change', () => this.set(name, 'hidden', hide.checked, hide.checked ? `Hide ${name}` : `Show ${name}`));
      const collision = el('select', {}, COLLISION_OPTIONS.map((c) => el('option', { value: c.value, selected: (o.collision ?? 'default') === c.value }, c.label)));
      collision.addEventListener('change', () => this.set(name, 'collision', collision.value, `Collision of ${name}`));
      this.list.append(el('div', { class: `material-row${o.hidden ? ' hidden-mat' : ''}` },
        img,
        el('div', { class: 'material-info' },
          el('div', { class: 'material-name mono', title: name }, name),
          el('div', { class: 'faint small' }, meta.found ? `${BLEND_LABEL[meta.blend] ?? meta.blend} · ${meta.techset}` : 'Not in the pack (stock CoD4 material)'),
          el('div', { class: 'material-controls' },
            el('label', { class: 'small', title: 'Do not draw or build this material' }, hide, ' hide'),
            collision))));
    }
    if (!names.length) this.list.append(el('p', { class: 'faint' }, 'No materials match.'));
  },

  set(name, key, value, label) {
    this.ctx.store.change(label, (p) => {
      p.materials ??= {};
      p.materials[name] ??= {};
      if (value === false || value === 'default') delete p.materials[name][key];
      else p.materials[name][key] = value;
      if (!Object.keys(p.materials[name]).length) delete p.materials[name];
    });
    this.render();
  },
};
