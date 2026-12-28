import { el, clear, section, hint } from '../core/dom.js';
import { button, buttonRow, numberField, textField, toggleField, selectField } from '../ui/widgets.js';

const defaults = () => ({ schema: 1, enabled: false, entry: 'main', maxPlayers: 4, maxAlive: 2,
  firstRound: 1, baseCount: 1, perRound: 1, intermission: 3, roundProfile: 0, meleeDamage: 70, scripts: [], spawners: [], zones: [] });
const MAX_SOURCE_BYTES = 4 * 1024 * 1024;
const bytes = (text) => new TextEncoder().encode(text).length;
const sourceEditor = (value, readonly = false) => {
  const editor = el('textarea', { class: 'mono', rows: 20, spellcheck: false, readonly,
    'aria-label': readonly ? 'Source preview' : 'Zombies script source',
    style: { width: '100%', resize: 'vertical', boxSizing: 'border-box', tabSize: '2', whiteSpace: 'pre',
      background: 'var(--ink-2)', color: 'var(--text)', border: '1px solid var(--line-2)',
      padding: '14px', fontFamily: 'var(--mono)', fontSize: '14px', lineHeight: '22px', minHeight: '180px' } });
  editor.value = value;
  editor.setSelectionRange(0, 0);
  editor.scrollTop = 0;
  return editor;
};
const uniqueName = (name, scripts) => {
  const base = name.replace(/\.gsc$/i, '.zs');
  let result = base;
  for (let suffix = 2; scripts.some((s) => s.name === result); suffix++) {
    result = base.replace(/(\.zs)?$/i, `_${suffix}.zs`);
  }
  return result;
};

export default {
  id: 'zombies', title: 'Zombies', icon: 'Z', tip: 'Round scripts, zombie spawners and zones',
  mount(node, ctx) {
    this.ctx = ctx;
    this.selectedScript = 0;
    this.form = el('div');
    this.diagnostics = el('div', { class: 'mono small', 'aria-live': 'polite' });
    node.append(el('h2', { class: 'dock-title' }, 'Zombies'),
      hint('Author scripts and spawn metadata for the dedicated server. The initial AI backend supports up to six replicated bots.'),
      this.form, buttonRow(button('Check scripts and metadata', () => this.check(true), { kind: 'primary' })), this.diagnostics);
    ctx.store.on((_project, reason) => {
      if (this.committing) return;
      if (reason === 'save') return;
      if (reason === 'load') { this.closeWorkspace(false, false); this.selectedScript = 0; }
      clearTimeout(this.editorTimer);
      this.render();
    });
  },
  show() { this.ctx.setLayer('gameplay', true); this.ctx.layer.setModeFilter(0); this.render(); },
  hide() { this.closeWorkspace(); this.commitEditor(); this.ctx.view.setTool(null); },
  edit(label, fn) {
    this.ctx.store.change(label, (p) => { p.zombies ??= defaults(); fn(p.zombies); });
  },
  commitEditor() {
    clearTimeout(this.editorTimer);
    const index = this.editorIndex;
    const script = this.ctx.store.project?.zombies?.scripts?.[index];
    if (!script || !this.editor || script.source === this.editor.value) return;
    this.committing = true;
    try { this.edit('Edit Zombies script', (z) => { z.scripts[index].source = this.editor.value; }); }
    finally { this.committing = false; }
  },
  render() {
    const previous = this.workspace && this.editor ? { name: this.ctx.store.project?.zombies?.scripts?.[this.editorIndex]?.name,
      start: this.editor.selectionStart, end: this.editor.selectionEnd, scroll: this.editor.scrollTop } : null;
    clear(this.form);
    this.editor = null;
    const p = this.ctx.store.project;
    if (!p) { this.form.append(hint('Load a map first.')); return; }
    const z = p.zombies ?? defaults();
    const settings = [['Players', 'maxPlayers', 1, 4], ['Active zombies', 'maxAlive', 1, 6],
      ['First round', 'firstRound', 1, 10000], ['Round one count', 'baseCount', 1, 6],
      ['Additional zombies per round', 'perRound', 0, 6], ['Melee damage', 'meleeDamage', 1, 1000], ['Intermission (seconds)', 'intermission', 0, 60]];
    const scripts = el('div', { style: this.workspace ? { display: 'grid', gridTemplateRows: 'auto auto minmax(0, 1fr) auto auto',
      gap: '8px', height: '100%', minHeight: '0' } : {} });
    this.selectedScript = Math.max(0, Math.min(this.selectedScript, z.scripts.length - 1));
    if (z.scripts.length) {
      const index = this.selectedScript;
      const script = z.scripts[index];
      const editor = this.editor = sourceEditor(script.source);
      if (this.workspace) Object.assign(editor.style, { height: '100%', minHeight: '0', resize: 'none' });
      this.editorIndex = index;
      const position = el('div', { class: 'hint mono' });
      const updatePosition = () => {
        const before = editor.value.slice(0, editor.selectionStart);
        const line = before.split('\n').length;
        const column = before.length - before.lastIndexOf('\n');
        position.textContent = `Line ${line}, column ${column} · ${editor.value.split('\n').length} lines`;
      };
      editor.addEventListener('input', () => {
        clearTimeout(this.editorTimer);
        this.editorTimer = setTimeout(() => this.commitEditor(), 500);
        updatePosition();
      });
      editor.addEventListener('blur', () => this.commitEditor());
      editor.addEventListener('click', updatePosition);
      editor.addEventListener('keyup', updatePosition);
      editor.addEventListener('keydown', (event) => {
        if (event.key === 'Tab') {
          event.preventDefault();
          editor.setRangeText('  ', editor.selectionStart, editor.selectionEnd, 'end');
          editor.dispatchEvent(new Event('input'));
        } else if (event.key === 'Enter' && (event.ctrlKey || event.metaKey)) {
          event.preventDefault();
          this.check(false);
        } else if (event.key.toLowerCase() === 's' && (event.ctrlKey || event.metaKey)) {
          event.preventDefault(); event.stopPropagation(); this.saveScripts();
        }
      });
      updatePosition();
      scripts.append(selectField('Source file', z.scripts.map((s, i) => ({ value: i, label: s.name })), index,
        (value) => { this.commitEditor(); this.selectedScript = value; this.render(); }),
      textField('Name', script.name, (value) => { this.commitEditor(); this.edit('Rename Zombies script', (d) => { d.scripts[index].name = value; }); }),
      editor, position,
      buttonRow(button('Export selected', () => { this.commitEditor(); this.download(script.name, this.editor.value); }),
        button('Remove selected', () => {
          if (window.confirm(`Remove ${script.name} from this project?`)) this.edit('Remove Zombies script', (d) => { d.scripts.splice(index, 1); });
        }, { kind: 'danger' })));
    } else scripts.append(hint('Add source, import a file, or use the round template.'));
    const spawners = el('div', { class: 'list' });
    for (const s of z.spawners) spawners.append(button(`#${s.id} · zone ${s.zone || 'any'}`, () => { this.ctx.store.select({ kind: 'zspawner', id: s.id }); this.ctx.frame(); }));
    const zones = el('div', { class: 'list' });
    for (const s of z.zones) zones.append(button(`${s.name} #${s.id}${s.active ? ' · active' : ''}`, () => { this.ctx.store.select({ kind: 'zzone', id: s.id }); this.ctx.frame(); }));
    this.form.append(
      section('Mode', selectField('Round rules', [{ value: 0, label: 'Custom linear' }, { value: 1, label: 'WaW Nacht' }], z.roundProfile ?? 0,
        (v) => this.edit('Set round rules', (d) => { d.roundProfile = v; })),
        hint('WaW Nacht supplies round population, health, movement and a 10-second intermission. Melee damage is an adapter setting.'), toggleField('Enable Zombies', z.enabled, (v) => this.edit('Toggle Zombies', (d) => { d.enabled = v; })),
        ...settings.map(([label, key, min, max]) => numberField(label, z[key] ?? defaults()[key], (v) => this.edit(`Set ${label}`, (d) => { d[key] = key === 'intermission' ? v : Math.round(v); }), { min, max, step: 1 })),
        textField('Entry function', z.entry, (v) => this.edit('Set script entry', (d) => { d.entry = v; }))),
      section('Scripts', buttonRow(button('Open script editor', () => this.openWorkspace(), { kind: 'primary', disabled: !z.scripts.length })),
      buttonRow(button('Use round template', () => this.useTemplate()),
        button('Import .zs files', () => this.pickSources(false)), button('Import GSC / convert', () => this.pickSources(true))),
      hint('GSC imports open a conversion preview. Only supported source syntax and registered natives compile. Save the project to persist edits.'),
      this.workspace ? hint('Source editing is open in the script workspace.') :
        el('details', {}, el('summary', {}, 'Quick source edit'), scripts),
      buttonRow(button('Add script', () => this.addScripts([{ name: 'script.zs', source: z.scripts.length ?
        `fn helper_${z.scripts.length + 1}() {\n  wait(0);\n}\n` : 'fn main() {\n  wait(0);\n}\n' }])),
        button('Check scripts', () => this.check(false), { kind: 'primary' }))),
      section('Zombie spawners', buttonRow(button('Place spawner (click)', () => this.place(false))), spawners),
      section('Zones', buttonRow(button('Place zone (click)', () => this.place(true))), zones),
      hint('Player spawns use Gameplay. Navigation uses Waypoints. Doors, perks and asset conversion need additional native bindings.'));
    if (this.workspace) {
      clear(this.workspaceContent); this.workspaceContent.append(scripts);
      if (previous?.name === z.scripts[this.selectedScript]?.name && this.editor) {
        this.editor.setSelectionRange(previous.start, previous.end); this.editor.scrollTop = previous.scroll;
      }
    }
  },
  openWorkspace() {
    if (this.workspace) { this.editor?.focus(); return; }
    this.commitEditor();
    const dialog = this.workspace = el('dialog', { 'aria-label': 'Zombies script editor', style: {
      width: 'min(1400px, 96vw)', height: '90vh', maxWidth: '96vw', maxHeight: '94vh', padding: '20px',
      background: 'var(--panel)', color: 'var(--text)', border: '1px solid var(--line-2)',
      display: 'flex', flexDirection: 'column', gap: '12px', overflow: 'hidden' } });
    this.workspaceContent = el('div', { style: { flex: '1', minHeight: '0' } });
    this.workspaceDiagnostics = el('div', { class: 'mono small', 'aria-live': 'polite', style: {
      maxHeight: '22vh', overflow: 'auto', display: 'grid', gap: '4px' } });
    dialog.append(el('h2', { style: { margin: '0' } }, 'Zombies script editor'),
      buttonRow(button('Check scripts (Ctrl+Enter)', () => this.check(false), { kind: 'primary' }),
        button('Save project (Ctrl+S)', () => this.saveScripts()), button('Import .zs files', () => this.pickSources(false)),
        button('Import GSC / convert', () => this.pickSources(true)), button('Close editor', () => dialog.close())),
      this.workspaceContent, this.workspaceDiagnostics,
      hint('Tab indents. Diagnostics jump to source. Edits join project undo history; Save project persists the map and scripts.'));
    dialog.addEventListener('close', () => this.closeWorkspace());
    document.body.append(dialog); dialog.showModal(); this.render();
    if (this.lastDiagnostics) this.showDiagnostics(...this.lastDiagnostics);
    this.editor?.focus(); this.editor?.setSelectionRange(0, 0);
    if (this.editor) this.editor.scrollTop = 0;
  },
  closeWorkspace(commit = true, render = true) {
    if (!this.workspace) return;
    if (commit) this.commitEditor();
    clearTimeout(this.editorTimer);
    this.workspace.remove(); this.workspace = null; this.workspaceContent = null; this.workspaceDiagnostics = null;
    if (render) this.render();
  },
  async saveScripts() {
    try { this.commitEditor(); await this.ctx.store.save(); this.message('Project and scripts saved.'); }
    catch (error) { this.message(error.message); }
  },
  message(text) {
    this.diagnostics.textContent = text;
    if (this.workspaceDiagnostics) this.workspaceDiagnostics.textContent = text;
  },
  addScripts(sources) {
    this.commitEditor();
    const current = this.ctx.store.project?.zombies?.scripts ?? [];
    if (current.length + sources.length > 128 || [...current, ...sources].reduce((n, s) => n + bytes(s.source), 0) > MAX_SOURCE_BYTES) {
      this.message('Scripts are limited to 128 files and 4 MiB total.');
      return false;
    }
    this.selectedScript = current.length;
    this.edit('Import Zombies sources', (z) => {
      for (const source of sources) z.scripts.push({ name: uniqueName(source.name, z.scripts), source: source.source });
    });
    return true;
  },
  pickSources(gsc) {
    this.commitEditor();
    const input = el('input', { type: 'file', accept: gsc ? '.gsc' : '.zs', multiple: !gsc });
    input.addEventListener('change', async () => {
      try {
        const files = Array.from(input.files);
        if (files.some((file) => !file.name.toLowerCase().endsWith(gsc ? '.gsc' : '.zs'))) throw new Error('Choose source files with the expected extension.');
        if (files.reduce((n, f) => n + f.size, 0) > MAX_SOURCE_BYTES) throw new Error('Source import exceeds 4 MiB.');
        const sources = await Promise.all(files.map(async (file) => ({ name: file.name, source: await file.text() })));
        if (gsc && sources[0]) await this.previewGsc(sources[0]);
        else if (sources.length) this.addScripts(sources);
      } catch (error) { this.message(error.message); }
    });
    input.click();
  },
  download(name, source) {
    const url = URL.createObjectURL(new Blob([source], { type: 'text/plain;charset=utf-8' }));
    const anchor = el('a', { href: url, download: name.split(/[\\/]/).at(-1) });
    document.body.append(anchor); anchor.click(); anchor.remove();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  },
  async previewGsc(source) {
    const result = await this.ctx.api('tool/zombies/convert-gsc', source);
    const dialog = el('dialog', { 'aria-label': 'Review GSC conversion', style: { width: 'min(1100px, 90vw)', maxHeight: '90vh', overflow: 'auto' } });
    const generated = sourceEditor(result.source || '// No converted source: resolve parser diagnostics first.', true);
    const preview = el('div', { style: { display: 'grid', gridTemplateColumns: '1fr 1fr', gap: '12px' } },
      el('div', {}, el('h3', {}, source.name), sourceEditor(source.source, true)),
      el('div', {}, el('h3', {}, 'Converted zscript'), generated));
    const diagnostics = el('pre', { class: 'mono small', style: { whiteSpace: 'pre-wrap' } }, result.ok ?
      'Conversion compiles successfully. Review native bindings and task ownership before adding it.' :
      result.diagnostics.map((d) => `${d.file}:${d.line}:${d.column}: ${d.message}`).join('\n'));
    dialog.append(el('h2', {}, 'Review GSC conversion'), hint('This preview leaves your project unchanged. Full WaW engine scripts require porting unsupported syntax and native APIs.'),
      preview, diagnostics, buttonRow(
        button('Close', () => dialog.close()),
        button('Export converted draft', () => this.download(source.name.replace(/\.gsc$/i, '.zs'), result.source), { disabled: !result.source }),
        button('Add converted script', () => { if (this.addScripts([{ name: source.name, source: result.source }])) dialog.close(); },
          { kind: 'primary', disabled: !result.ok || !result.source })));
    dialog.addEventListener('close', () => dialog.remove(), { once: true });
    document.body.append(dialog);
    dialog.showModal();
  },
  showDiagnostics(result, metadata) {
    this.lastDiagnostics = [result, metadata];
    for (const target of [this.diagnostics, this.workspaceDiagnostics].filter(Boolean)) {
    clear(target);
    if (metadata && !result.enabled) {
      target.append(hint('Enable Zombies to check mode metadata. Check scripts is available while the mode is disabled.'));
    } else if (result.ok) {
      target.append(hint(metadata ? 'Scripts and metadata compile successfully.' : 'All source files compile successfully.'));
    }
    for (const item of result.diagnostics ?? []) {
      const diagnostic = button(`${item.file}:${item.line}:${item.column}: ${item.message}`, () => this.jumpTo(item));
      Object.assign(diagnostic.style, { whiteSpace: 'normal', textAlign: 'left', justifyContent: 'flex-start' });
      target.append(diagnostic);
    }
    }
  },
  jumpTo(item) {
    this.commitEditor();
    const index = this.ctx.store.project?.zombies?.scripts.findIndex((s) => s.name === item.file) ?? -1;
    if (index < 0) return;
    this.selectedScript = index;
    if (this.workspace) this.render(); else this.openWorkspace();
    const lines = this.editor.value.split('\n');
    const row = Math.max(0, Math.min((item.line || 1) - 1, lines.length - 1));
    const offset = lines.slice(0, row).reduce((n, line) => n + line.length + 1, 0) + Math.min((item.column || 1) - 1, lines[row].length);
    this.editor.focus(); this.editor.setSelectionRange(offset, offset + 1);
    this.editor.scrollTop = row * (parseFloat(getComputedStyle(this.editor).lineHeight) || 18);
  },
  place(zone) {
    this.ctx.view.setTool({ label: zone ? 'Place Zombies zone' : 'Place zombie spawner',
      hint: 'Click the floor, then edit the position and properties in the inspector.',
      onPick: (hit) => {
        const id = this.ctx.store.newId();
        const p = hit.point.toArray().map((v) => Math.round(v * 100) / 100);
        this.edit(zone ? 'Add Zombies zone' : 'Add zombie spawner', (d) => {
          if (zone) d.zones.push({ id, name: `Zone ${id}`, p: [p[0], p[1] + 2, p[2]], size: [10, 4, 10], yaw: 0, active: true });
          else d.spawners.push({ id, zone: 0, p, yaw: 0 });
        });
        this.ctx.store.select({ kind: zone ? 'zzone' : 'zspawner', id });
      } });
  },
  async useTemplate() {
    this.commitEditor();
    if (this.ctx.store.project?.zombies?.scripts?.length && !window.confirm('Replace the current Zombies scripts with the round template?')) return;
    try {
      await this.ctx.store.flush();
      const result = await this.ctx.api('tool/zombies/check', {});
      this.selectedScript = 0;
      this.edit('Use Zombies round template', (d) => { d.entry = 'main'; d.scripts = [{ name: 'rounds.zs', source: result.template }]; });
    } catch (error) { this.message(error.message); }
  },
  async check(metadata = true) {
    try {
      this.commitEditor();
      await this.ctx.store.flush();
      const result = await this.ctx.api(metadata ? 'tool/zombies/check' : 'tool/zombies/scripts/check', {});
      this.showDiagnostics(result, metadata);
    } catch (error) { this.message(error.message); }
  },
};
