import { el, clear, section, hint } from '../core/dom.js';
import { button, buttonRow } from '../ui/widgets.js';

const STATE_ICON = { pending: '·', running: '▶', done: '✓', failed: '✕', skipped: '–' };

export default {
  id: 'capture',
  title: 'Capture',
  icon: '⦿',
  tip: 'Rip a map from a running Call of Duty game',

  mount(node, ctx) {
    this.ctx = ctx;
    this.pid = 0;
    this.process = null;
    this.game = 't9';
    this.gameSelect = el('select', { class: 'mono' });
    this.gameSelect.addEventListener('change', () => { this.game = this.gameSelect.value; this.resetCheck(); });
    this.mapName = el('input', { type: 'text', placeholder: 'e.g. nuketown84 - becomes the capture folder name', class: 'mono' });
    this.mapName.addEventListener('input', () => this.updateButtons());
    this.attachLabel = el('div', { class: 'small faint' }, 'No process attached.');
    this.checkLabel = el('div', { class: 'small' });
    this.extractButton = button('Extract', () => this.extract(), { kind: 'primary' });
    this.cancelButton = button('Cancel', () => this.cancel());
    this.openButton = button('Open in Import', () => this.openCapture());
    this.steps = el('div', { class: 'capture-steps' });
    this.log = el('pre', { class: 'capture-log mono small' });
    this.paths = el('div', { class: 'capture-paths' });

    node.append(
      el('h2', { class: 'dock-title' }, 'Capture'),
      hint('Rip a map from the running game: geometry, models, textures, colours, collision, terrain and lighting, ready for Import. The game is only read - nothing is written to it.'),
      section('1  Game', this.gameSelect),
      section('2  Map name', this.mapName),
      section('3  Attach', this.attachLabel, buttonRow(button('Attach to game…', () => this.openAttach()))),
      section('4  In game', hint('Load into the map (a private match keeps it up long enough), then check.'), this.checkLabel,
        buttonRow(button('Check', () => this.check()))),
      section('5  Extract', buttonRow(this.extractButton, this.cancelButton, this.openButton), this.steps),
      section('Log', this.log),
      section('Helpers', this.paths));
    this.loadInfo();
    this.updateButtons();
  },

  show() {
    this.poll();
  },

  async loadInfo() {
    try {
      this.info = await this.ctx.api('tool/capture/info');
    } catch (error) {
      this.ctx.toast(error.message, 'error');
      return;
    }
    clear(this.gameSelect).append(...this.info.games.map((g) => el('option', { value: g.id, disabled: !g.available, selected: g.id === this.game },
      g.available ? g.name : `${g.name} (coming)`)));
    this.renderPaths();
    this.poll();
  },

  renderPaths() {
    const i = this.info;
    const field = (label, key, value, ok) => {
      const input = el('input', { type: 'text', class: 'mono', value });
      input.addEventListener('change', async () => {
        try {
          this.info = await this.ctx.api('tool/capture/settings', { [key]: input.value });
          this.renderPaths();
        } catch (error) { this.ctx.toast(error.message, 'error'); }
      });
      return el('label', { class: 'field' }, el('span', {}, label, ok === false ? el('b', { class: 'warn' }, '  missing') : ''), input);
    };
    clear(this.paths).append(
      field('Captures folder', 'captures', i.captures),
      field('Python', 'python', i.python),
      el('div', { class: 'small faint' }, `Optional asset names: one per line in any .txt under ${i.names} (otherwise models and textures are named by hash).`),
      el('div', { class: 'small faint' }, i.toolsFound ? `Scripts (shading, lighting): ${i.tools}` : 'tools/cw_capture not found beside the tool - run it from its repo build.'));
  },

  async openAttach() {
    const modal = document.getElementById('modal');
    const list = el('div', { class: 'list attach-list' }, el('div', { class: 'small faint' }, 'Looking for windows…'));
    const close = () => { modal.hidden = true; };
    clear(modal).append(el('div', { class: 'modal-card attach-card' },
      el('h3', {}, 'Attach to game'),
      hint('Pick the game\'s process. It is opened for reading only.'),
      list,
      buttonRow(button('Refresh', () => fill()), button('Cancel', close))));
    modal.hidden = false;
    const hintExe = this.info?.games.find((g) => g.id === this.game)?.exeHint?.toLowerCase().replace('.exe', '') ?? '';
    const fill = async () => {
      let processes = [];
      try { processes = await this.ctx.api('tool/capture/processes'); } catch (error) { this.ctx.toast(error.message, 'error'); }
      clear(list).append(...processes.map((p) => {
        const likely = hintExe && p.exe.toLowerCase().startsWith(hintExe);
        const row = el('button', { type: 'button', class: `list-row${likely ? ' likely' : ''}` },
          el('span', { class: 'mono' }, p.exe), el('span', { class: 'faint' }, ` ${p.title}`), el('span', { class: 'faint small' }, `  pid ${p.pid} · ${p.memoryMb} MB`));
        row.addEventListener('click', () => {
          this.pid = p.pid;
          this.process = p;
          this.attachLabel.textContent = `Attached: ${p.exe} (pid ${p.pid}) - ${p.title}`;
          close();
          this.check();
        });
        return row;
      }));
      if (!processes.length) list.append(el('div', { class: 'small faint' }, 'No windows found.'));
    };
    fill();
  },

  resetCheck() {
    this.checked = false;
    this.checkLabel.textContent = '';
    this.updateButtons();
  },

  async check() {
    if (!this.pid) {
      this.checkLabel.textContent = 'Attach to the game first.';
      return;
    }
    this.checkLabel.textContent = 'Checking…';
    try {
      const r = await this.ctx.api('tool/capture/check', { game: this.game, pid: this.pid });
      this.checked = r.ok;
      this.gameMap = r.gameMap;
      this.checkLabel.textContent = r.ok ? `In game: ${r.gameMap} (${r.exe})` : `Not ready: ${r.error}`;
      this.checkLabel.className = `small ${r.ok ? 'ok' : 'warn'}`;
      if (r.ok && !this.mapName.value) this.mapName.value = r.gameMap;
    } catch (error) {
      this.checked = false;
      this.checkLabel.textContent = error.message;
    }
    this.updateButtons();
  },

  updateButtons() {
    const running = this.status?.state === 'running';
    this.extractButton.disabled = running || !this.checked || !this.mapName.value.trim();
    this.cancelButton.disabled = !running;
    this.openButton.disabled = !(this.status && ['done', 'failed'].includes(this.status.state) && this.status.map);
  },

  async extract() {
    try {
      this.status = await this.ctx.api('tool/capture/start', { game: this.game, map: this.mapName.value.trim(), pid: this.pid });
      this.render();
      this.poll();
    } catch (error) {
      this.ctx.toast(error.message, 'error');
    }
  },

  async cancel() {
    try { this.status = await this.ctx.api('tool/capture/cancel', {}); } catch { }
  },

  async poll() {
    clearTimeout(this.timer);
    try {
      this.status = await this.ctx.api('tool/capture/status');
      this.render();
    } catch { }
    if (this.status?.state === 'running') this.timer = setTimeout(() => this.poll(), 1000);
  },

  render() {
    const s = this.status;
    if (!s) return;
    clear(this.steps).append(...s.steps.map((step) => el('div', { class: `capture-step ${step.state}` },
      el('span', { class: 'capture-icon' }, STATE_ICON[step.state] ?? '·'),
      el('div', {},
        el('div', {}, step.title, step.optional ? el('span', { class: 'faint small' }, '  optional') : '',
          step.seconds ? el('span', { class: 'faint small' }, `  ${step.seconds.toFixed(0)} s`) : ''),
        el('div', { class: 'small faint' }, step.detail || step.hint)))));
    if (s.state !== 'idle') {
      this.steps.prepend(el('div', { class: `capture-state ${s.state}` }, `${s.state.toUpperCase()} - ${s.map}${s.gameMap ? ` (${s.gameMap})` : ''} → ${s.folder}`));
    }
    const atBottom = this.log.scrollTop + this.log.clientHeight >= this.log.scrollHeight - 8;
    this.log.textContent = s.log.join('\n');
    if (atBottom) this.log.scrollTop = this.log.scrollHeight;
    this.updateButtons();
  },

  async openCapture() {
    try {
      await this.ctx.api('tool/pack', { path: this.info.captures });
      this.ctx.goto('import');
      await this.ctx.loadMap(this.status.map);
    } catch (error) {
      this.ctx.toast(error.message, 'error');
    }
  },
};
