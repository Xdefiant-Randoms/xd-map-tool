import { el, clear } from '../core/dom.js';
import { button } from '../ui/widgets.js';

const ICON = { error: '✖', warning: '⚠', info: 'ℹ' };
const PAGE_NAME = { gameplay: 'Gameplay', waypoints: 'Waypoints', collision: 'Collision', models: 'Models', materials: 'Materials', build: 'Build' };

export default {
  id: 'validate',
  title: 'Validate',
  icon: '✓',
  tip: 'Checklist before building',
  separator: true,

  mount(node, ctx) {
    this.ctx = ctx;
    this.summary = el('div', { class: 'validate-summary' });
    this.list = el('div', { class: 'issue-list' });
    node.append(
      el('h2', { class: 'dock-title' }, 'Validate'),
      el('div', { class: 'button-row' }, button('Run checks', () => this.run(), { kind: 'primary' })),
      this.summary,
      this.list);
  },

  show() {
    this.run();
  },

  async run() {
    const runId = (this.runId = (this.runId ?? 0) + 1);
    clear(this.list);
    clear(this.summary);
    if (!this.ctx.store.project) {
      this.list.append(el('p', { class: 'faint' }, 'Load a map first.'));
      return;
    }
    this.summary.append(el('p', { class: 'faint' }, 'Checking…'));
    try {
      await this.ctx.api('project', this.ctx.store.project);
      const { issues } = await this.ctx.api('tool/validate');
      if (runId !== this.runId) return;
      clear(this.list);
      clear(this.summary);
      const errors = issues.filter((i) => i.level === 'error').length;
      const warnings = issues.filter((i) => i.level === 'warning').length;
      this.summary.append(el('div', { class: `verdict ${errors ? 'bad' : warnings ? 'meh' : 'good'}` },
        errors ? `${errors} problem(s) to fix before building` : warnings ? `Buildable, with ${warnings} warning(s)` : 'Ready to build'));
      for (const issue of issues.sort((a, b) => ['error', 'warning', 'info'].indexOf(a.level) - ['error', 'warning', 'info'].indexOf(b.level))) {
        this.list.append(el('div', { class: `issue ${issue.level}` },
          el('span', { class: 'issue-icon' }, ICON[issue.level]),
          el('div', { class: 'issue-text' }, issue.message),
          issue.page && PAGE_NAME[issue.page] ? button(`Open ${PAGE_NAME[issue.page]}`, () => this.ctx.goto(issue.page)) : null));
      }
    } catch (error) {
      if (runId !== this.runId) return;
      clear(this.summary);
      this.ctx.toast(error.message, 'error');
    }
  },
};
