import { el, clear, section, hint, formatBytes } from '../core/dom.js';
import { post } from '../core/api.js';
import { textField, numberField, vec3Field, selectField, button, buttonRow } from '../ui/widgets.js';

const WORLDS = [
  { value: '71D852A85FB2F6030004321A380434F7', label: 'Ubermap_Dev (recommended)' },
  { value: '3668D4135E956C9F00031B698F4DFE2F', label: 'Ubermap_Alpha' },
  { value: '1246CAC96373D7F60004B07352021EB0', label: 'Ubermap_Beta' },
];

export default {
  id: 'build',
  title: 'Build',
  icon: '⬇',
  tip: 'Build the .xdmap package',

  mount(node, ctx) {
    this.ctx = ctx;
    this.form = el('div');
    this.result = el('div', { class: 'build-result' });
    this.buildButton = button('Build package', () => this.build(), { kind: 'primary big' });
    this.uidInput = el('input', { type: 'text', class: 'mono', placeholder: 'Existing XDefiant map UID' });
    node.append(
      el('h2', { class: 'dock-title' }, 'Build'),
      hint('Writes export\\<name>.xdmap next to the tool: collision, spawns, objectives, volumes, waypoints, lighting and a preview image taken from the viewport.'),
      this.form,
      buttonRow(this.buildButton, button('Open export folder', () => post('shell.open-export'))),
      this.result,
      section('Collision only (testing)',
        el('p', { class: 'small faint' }, 'Write just the .xdcol under an existing map UID, to try the collision on a retail map in xd-server.'),
        this.uidInput,
        buttonRow(button('Export .xdcol', () => this.exportCollision()))));
    ctx.store.on((p, reason) => { if (reason !== 'change') this.render(); });
  },

  show() {
    this.render();
  },

  edit(label, fn) {
    this.ctx.store.change(label, fn);
  },

  render() {
    clear(this.form);
    const p = this.ctx.store.project;
    if (!p) {
      this.form.append(el('p', { class: 'faint' }, 'Load a map first.'));
      this.buildButton.disabled = true;
      return;
    }
    this.buildButton.disabled = false;
    const uid = el('div', { class: 'uid-row' }, el('span', { class: 'mono small' }, p.uid ?? '—'),
      button('New UID', () => {
        if (!window.confirm('Give this map a new UID? Servers and players treat it as a different map.')) return;
        const hex = [...crypto.getRandomValues(new Uint8Array(16))].map((b) => b.toString(16).padStart(2, '0')).join('').toUpperCase();
        this.edit('New map UID', (d) => { d.uid = hex; });
      }));
    this.form.append(
      section('Package',
        textField('Map name', p.name, (v) => this.edit('Rename map', (d) => { d.name = v; })),
        textField('Author', p.author, (v) => this.edit('Set author', (d) => { d.author = v; })),
        el('div', { class: 'field-row' }, el('span', { class: 'field-label' }, 'Map UID'), uid)),
      section('Placement in the XDefiant world',
        el('p', { class: 'small faint' }, 'Where the map sits in the host world. The editor always works around the map\'s own origin; this is applied only to the package.'),
        selectField('Host world', WORLDS, p.baseWorld ?? WORLDS[0].value, (v) => this.edit('Change host world', (d) => { d.baseWorld = v; })),
        vec3Field('Offset (m)', p.import.offset, (v) => this.edit('Move map in world', (d) => { d.import.offset = v; })),
        numberField('Turn', p.import.yaw, (v) => this.edit('Turn map in world', (d) => { d.import.yaw = v; }), { step: 15, unit: '°' }),
        numberField('Scale', p.import.scale, (v) => this.edit('Scale map', (d) => { d.import.scale = v; }), { step: 0.05, min: 0.1, tip: 'CoD units are inches; 1.0 keeps real size' })));
  },

  async build() {
    this.buildButton.disabled = true;
    clear(this.result).append(el('p', { class: 'faint' }, 'Building…'));
    try {
      await this.ctx.store.flush();
      const preview = this.ctx.view.capture().split(',')[1];
      const r = await this.ctx.api('tool/build', { preview });
      clear(this.result).append(el('div', { class: `panel ${r.ok ? 'ok-card' : 'bad-card'}` },
        el('h3', {}, r.ok ? 'Package built' : 'Package written but failed verification'),
        el('dl', { class: 'stats' },
          el('dt', {}, 'File'), el('dd', { class: 'mono small' }, r.file),
          el('dt', {}, 'Size'), el('dd', {}, formatBytes(r.size)),
          el('dt', {}, 'Map UID'), el('dd', { class: 'mono small' }, r.uid),
          el('dt', {}, 'SHA-256'), el('dd', { class: 'mono small', title: r.sha256 }, `${r.sha256.slice(0, 16)}…`)),
        el('table', { class: 'sections' }, el('tr', {}, el('th', {}, 'Section'), el('th', {}, 'Size'), el('th', {}, 'Hash')),
          r.sections.map((s) => el('tr', {}, el('td', { class: 'mono' }, s.kind), el('td', {}, formatBytes(s.size)), el('td', {}, s.hashOk ? '✓' : '✖'))))));
      this.ctx.toast('Package built', 'ok');
    } catch (error) {
      clear(this.result).append(el('pre', { class: 'mono small', style: { whiteSpace: 'pre-wrap' } }, error.message));
      this.ctx.toast(error.message, 'error');
    } finally {
      this.buildButton.disabled = false;
    }
  },

  async exportCollision() {
    try {
      await this.ctx.store.flush();
      const r = await this.ctx.api('tool/export/xdcol', { uid: this.uidInput.value.trim() });
      this.ctx.toast(`Wrote ${r.file}`, 'ok');
    } catch (error) {
      this.ctx.toast(error.message, 'error');
    }
  },
};
