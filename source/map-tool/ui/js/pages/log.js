import { el } from '../core/dom.js';

const MAX_LINES = 3000;
let host = null;
const pending = [];

export function appendLogs(entries) {
  if (!Array.isArray(entries)) return;
  if (!host) {
    pending.push(...entries);
    if (pending.length > MAX_LINES) pending.splice(0, pending.length - MAX_LINES);
    return;
  }
  const stick = host.scrollTop + host.clientHeight >= host.scrollHeight - 4;
  for (const entry of entries) host.append(el('div', { class: entry.level }, `[${entry.level}] ${entry.text}`));
  while (host.childElementCount > MAX_LINES) host.firstElementChild.remove();
  if (stick) host.scrollTop = host.scrollHeight;
}

export default {
  id: 'log',
  title: 'Log',
  icon: '≡',
  tip: 'What the tool did',
  layout: 'full',

  mount(node) {
    host = el('div', { class: 'log' });
    node.append(host);
    appendLogs(pending.splice(0));
  },
};
