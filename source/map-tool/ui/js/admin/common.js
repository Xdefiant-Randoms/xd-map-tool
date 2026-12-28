import { api } from '../api.js';
import { el, toast } from '../ui.js';

export const session = { name: '' };

export function pageHead(title, description, ...tools) {
  return el('header', { class: 'page-head' },
    el('div', {}, el('h1', {}, title), description ? el('p', {}, description) : null),
    tools.length ? el('div', { class: 'tools' }, tools) : null);
}

export function section(title, ...children) {
  return el('section', { class: 'section' }, title ? el('h2', {}, title) : null, children);
}

export async function act(path, body, button) {
  if (button) button.disabled = true;
  try {
    const result = await api(path, body);
    toast(result.message || 'Done.', 'ok');
    return true;
  } catch (error) {
    toast(error.message, 'bad');
    return false;
  } finally {
    if (button) button.disabled = false;
  }
}

export function teamClass(team) {
  return team === 1 ? 'bravo' : 'alpha';
}

export function copy(text) {
  if (!navigator.clipboard) {
    toast(text);
    return;
  }
  navigator.clipboard.writeText(text).then(() => toast(`Copied ${text}`), () => toast(text));
}

export function redraw(host, draw) {
  const key = host.contains(document.activeElement) ? document.activeElement.dataset?.focusKey : null;
  draw();
  if (key) host.querySelector(`[data-focus-key="${CSS.escape(key)}"]`)?.focus();
}

export const BAN_DURATIONS = [
  ['60', '1 hour'],
  ['1440', '1 day'],
  ['10080', '7 days'],
  ['43200', '30 days'],
  ['0', 'Permanent'],
];
