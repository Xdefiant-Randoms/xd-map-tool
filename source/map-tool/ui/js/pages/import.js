import { el, clear, section, hint, formatCount } from '../core/dom.js';
import { selectField, button, buttonRow } from '../ui/widgets.js';

const STAT_LABELS = [
  ['brushes', 'Brushes'], ['faces', 'Brush faces'], ['patches', 'Patches (curves, terrain)'], ['prefabs', 'Prefabs'],
  ['prefabsMissing', 'Prefabs missing'], ['models', 'Model placements'], ['uniqueModels', 'Unique models'],
  ['modelsMissing', 'Placements missing a model'], ['markers', 'Markers (spawns, nodes...)'], ['materials', 'Materials'],
  ['renderTriangles', 'Render triangles'], ['collisionTriangles', 'Collision triangles'],
];

const QUALITY = [
  { value: 4, label: 'Low (fast, blocky curves)' },
  { value: 8, label: 'Normal' },
  { value: 12, label: 'High (smooth arches and pipes)' },
];

export default {
  id: 'import',
  title: 'Import',
  icon: '⬒',
  tip: 'Load a CoD map source pack',

  mount(node, ctx) {
    this.ctx = ctx;
    this.selected = '';
    this.quality = 8;
    this.packPath = el('input', { type: 'text', placeholder: 'CoD4 pack folder, or a folder of Greyhound captures', class: 'mono' });
    this.mapList = el('div', { class: 'list' });
    this.loadButton = button('Load map', () => this.load(this.selected), { kind: 'primary' });
    this.stats = el('dl', { class: 'stats' });
    this.warnings = el('div', { class: 'warnings' });

    node.append(
      el('h2', { class: 'dock-title' }, 'Import'),
      hint('Two kinds of source: a CoD4 Radiant map source (the folder holding map_source and raw), or a folder of Cold War captures made with Greyhound (each map folder holding black_ops_cw\\placements and assets\\models).'),
      section('Source',
        this.packPath,
        buttonRow(button('Browse…', () => this.browse()), button('Use this folder', () => this.setPack(this.packPath.value)))),
      section('Maps', this.mapList,
        selectField('Curve quality', QUALITY, this.quality, (v) => { this.quality = v; }, { tip: 'How finely curved patches (arches, pipes) are tessellated' }),
        buttonRow(this.loadButton)),
      section('Imported scene', this.stats, this.warnings),
      section('Coming next',
        el('ul', { class: 'small faint' },
          el('li', {}, 'Compiled CoD4 maps (.ff) - for maps shipped without source'),
          el('li', {}, 'Cold War volume decals (projected graffiti and grime need the game\'s depth buffer)'),
          el('li', {}, 'glTF / OBJ model import (Models page)'))));
    ctx.store.on((p, reason) => { if (reason === 'load') this.refresh(); });
    this.refresh();
  },

  show() {
    this.refresh();
  },

  async refresh() {
    try {
      this.state = await this.ctx.api('tool/state');
      if (!this.selected) this.selected = this.state.lastMap && this.state.maps.includes(this.state.lastMap) ? this.state.lastMap : (this.state.maps[0] ?? '');
      this.render();
    } catch (error) {
      this.ctx.toast(error.message, 'error');
    }
  },

  render() {
    const s = this.state ?? {};
    this.packPath.value = s.pack ?? '';
    clear(this.mapList);
    for (const name of s.maps ?? []) {
      const item = el('button', { type: 'button', class: `list-item${name === this.selected ? ' selected' : ''}` }, el('span', {}, name));
      item.addEventListener('click', () => { this.selected = name; this.render(); });
      item.addEventListener('dblclick', () => this.load(name));
      this.mapList.append(item);
    }
    if (!(s.maps ?? []).length) this.mapList.append(el('p', { class: 'faint' }, s.pack ? 'No .map files in map_source.' : 'Choose a pack first.'));
    this.loadButton.disabled = !this.selected || !!s.loading || this.busy;
    this.loadButton.lastChild.textContent = this.busy ? `Loading ${this.selected}…` : 'Load map';

    clear(this.stats);
    clear(this.warnings);
    if (s.scene) {
      for (const [k, label] of STAT_LABELS) this.stats.append(el('dt', {}, label), el('dd', {}, formatCount(s.scene.stats[k])));
      for (const w of s.scene.warnings ?? []) this.warnings.append(el('div', {}, '⚠ ', w));
    } else {
      this.stats.append(el('dt', { class: 'faint' }, 'Nothing loaded yet'), el('dd'));
    }
  },

  async browse() {
    try {
      const picked = await this.ctx.api('tool/pick-folder', {});
      if (picked.path) await this.setPack(picked.path);
    } catch (error) { this.ctx.toast(error.message, 'error'); }
  },

  async setPack(path) {
    try {
      this.state = await this.ctx.api('tool/pack', { path });
      this.selected = this.state.maps[0] ?? '';
      this.render();
      this.ctx.toast(`${this.state.maps.length} map(s) found`, 'ok');
    } catch (error) { this.ctx.toast(error.message, 'error'); }
  },

  async load(name) {
    if (!name || this.busy) return;
    if (this.ctx.store.dirty && !window.confirm('The current project has unsaved changes. Load another map anyway?')) return;
    this.selected = name;
    this.busy = true;
    this.render();
    try {
      this.state = await this.ctx.loadMap(name, { subdivisions: this.quality });
    } catch (error) {
      this.ctx.toast(error.message, 'error');
      this.ctx.setHint('');
    } finally {
      this.busy = false;
      await this.refresh();
    }
  },
};
