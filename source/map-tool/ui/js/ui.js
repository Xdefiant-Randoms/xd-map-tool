const ICONS = {
  mark: '<path d="M8 6.5 16 17.5M16 6.5 8 17.5" stroke-width="2.6" stroke-linecap="round"/>',
  search: '<circle cx="11" cy="11" r="6.5"/><path d="m16 16 4.5 4.5" stroke-linecap="round"/>',
  users: '<circle cx="9" cy="8" r="3.5"/><path d="M2.5 20c.6-3.6 3.2-5.5 6.5-5.5s5.9 1.9 6.5 5.5M16 4.8a3.5 3.5 0 0 1 0 6.4M18 14.8c2 .7 3.2 2.4 3.5 5.2" stroke-linecap="round"/>',
  match: '<path d="M4 20 14 10M14 4h6v6l-6 6M4 4l6 6M4 4v4M4 4h4M20 20l-4-4M18 14l2 2-2 2-2-2" stroke-linecap="round" stroke-linejoin="round"/>',
  ban: '<circle cx="12" cy="12" r="8.5"/><path d="m6 6 12 12"/>',
  sliders: '<path d="M4 7h10M18 7h2M4 17h4M12 17h8" stroke-linecap="round"/><circle cx="16" cy="7" r="2"/><circle cx="10" cy="17" r="2"/>',
  grid: '<rect x="3" y="3" width="8" height="8" rx="1"/><rect x="13" y="3" width="8" height="8" rx="1"/><rect x="3" y="13" width="8" height="8" rx="1"/><rect x="13" y="13" width="8" height="8" rx="1"/>',
  bot: '<rect x="4.5" y="8" width="15" height="11" rx="3"/><path d="M12 4v4M9 13h.01M15 13h.01M2 13v2M22 13v2" stroke-linecap="round"/>',
  terminal: '<rect x="3" y="4.5" width="18" height="15" rx="2.5"/><path d="m7 10 3 2.5L7 15M12.5 15H17" stroke-linecap="round" stroke-linejoin="round"/>',
  shield: '<path d="M12 3 5 6v5.5c0 4.4 3 7.7 7 9.5 4-1.8 7-5.1 7-9.5V6z" stroke-linejoin="round"/><path d="m9 12 2 2 4-4" stroke-linecap="round" stroke-linejoin="round"/>',
  key: '<circle cx="8" cy="14" r="4"/><path d="m11 11 8-8M16 6l2.5 2.5M14 8l2 2" stroke-linecap="round"/>',
  gauge: '<path d="M4.5 17a8 8 0 1 1 15 0" stroke-linecap="round"/><path d="m12 13 4-5" stroke-linecap="round"/><circle cx="12" cy="13.5" r="1.3"/>',
  power: '<path d="M12 3v8" stroke-linecap="round"/><path d="M7 6.5a7.5 7.5 0 1 0 10 0" stroke-linecap="round"/>',
  logout: '<path d="M14 4h4a2 2 0 0 1 2 2v12a2 2 0 0 1-2 2h-4M10 16l-4-4 4-4M6 12h10" stroke-linecap="round" stroke-linejoin="round"/>',
  door: '<path d="M5 20V4.5A1.5 1.5 0 0 1 6.5 3H17a1.5 1.5 0 0 1 1.5 1.5V20M3 20h18M14.5 12h.01" stroke-linecap="round"/>',
  plug: '<path d="M9 3v5M15 3v5M6 8h12v3a6 6 0 0 1-12 0zM12 17v4" stroke-linecap="round" stroke-linejoin="round"/>',
  close: '<path d="m6 6 12 12M18 6 6 18" stroke-linecap="round"/>',
  clock: '<circle cx="12" cy="12" r="8.5"/><path d="M12 7.5V12l3 2" stroke-linecap="round"/>',
  play: '<path d="M8 5.5v13l10.5-6.5z" stroke-linejoin="round"/>',
  pause: '<path d="M8.5 5.5v13M15.5 5.5v13" stroke-width="2.6" stroke-linecap="round"/>',
  copy: '<rect x="8" y="8" width="12" height="12" rx="2"/><path d="M16 8V6a2 2 0 0 0-2-2H6a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h2"/>',
  empty: '<path d="M12 2 21 7v10l-9 5-9-5V7z" stroke-linejoin="round"/><path d="M8 12h8" stroke-linecap="round"/>',
  chevron: '<path d="m9 6 6 6-6 6" stroke-linecap="round" stroke-linejoin="round"/>',
  plus: '<path d="M12 5v14M5 12h14" stroke-linecap="round"/>',
  minus: '<path d="M5 12h14" stroke-linecap="round"/>',
  square: '<rect x="5.5" y="5.5" width="13" height="13" rx="1.5"/>',
  map: '<path d="M9 4 3.5 6v14L9 18l6 2 5.5-2V4L15 6z" stroke-linejoin="round"/><path d="M9 4v14M15 6v14"/>',
  route: '<circle cx="6" cy="18" r="2.2"/><circle cx="18" cy="6" r="2.2"/><path d="M6 15.8V12a3 3 0 0 1 3-3h6a3 3 0 0 0 3-3" stroke-linecap="round"/>',
  cube: '<path d="M12 3 4 7.5v9L12 21l8-4.5v-9z" stroke-linejoin="round"/><path d="M4 7.5 12 12l8-4.5M12 12v9" stroke-linejoin="round"/>',
};

export function icon(name) {
  const svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  svg.setAttribute('viewBox', '0 0 24 24');
  svg.setAttribute('fill', 'none');
  svg.setAttribute('stroke', 'currentColor');
  svg.setAttribute('stroke-width', '1.8');
  svg.setAttribute('aria-hidden', 'true');
  svg.innerHTML = ICONS[name] || ICONS.empty;
  return svg;
}

export function hydrateIcons(root = document) {
  for (const node of root.querySelectorAll('[data-icon]')) {
    if (!node.firstChild) node.append(icon(node.dataset.icon));
  }
}

export function el(tag, attrs = {}, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(attrs || {})) {
    if (value === undefined || value === null || value === false) continue;
    if (key.startsWith('on') && typeof value === 'function') node.addEventListener(key.slice(2), value);
    else if (key === 'class') node.className = value;
    else if (key === 'style' && typeof value === 'object') Object.assign(node.style, value);
    else if (key === 'dataset') Object.assign(node.dataset, value);
    else node.setAttribute(key, value === true ? '' : value);
  }
  for (const child of children.flat(Infinity)) {
    if (child === null || child === undefined || child === false) continue;
    node.append(child instanceof Node ? child : document.createTextNode(String(child)));
  }
  return node;
}

export function clear(node, ...children) {
  node.replaceChildren(...children.flat(Infinity).filter((c) => c !== null && c !== undefined && c !== false));
  return node;
}

export function duration(seconds) {
  seconds = Math.max(0, Math.floor(seconds));
  const d = Math.floor(seconds / 86400);
  const h = Math.floor((seconds % 86400) / 3600);
  const m = Math.floor((seconds % 3600) / 60);
  if (d) return `${d} d ${h} h`;
  if (h) return `${h} h ${m} min`;
  if (m) return `${m} min`;
  return `${seconds} s`;
}

export function clock(seconds) {
  seconds = Math.max(0, Math.floor(seconds));
  return `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, '0')}`;
}

export function ago(unixMs) {
  const s = Math.max(0, Math.round((Date.now() - unixMs) / 1000));
  if (s < 10) return 'just now';
  if (s < 60) return `${s} s ago`;
  return `${duration(s)} ago`;
}

export function when(unixMs) {
  return new Date(unixMs).toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' });
}

export function plural(n, one, many = `${one}s`) {
  return `${n} ${n === 1 ? one : many}`;
}

export function toast(message, kind = 'info') {
  let host = document.getElementById('toasts');
  if (!host) {
    host = el('div', { class: 'toasts', id: 'toasts', 'aria-live': 'polite' });
    document.body.append(host);
  }
  const node = el('div', { class: `toast ${kind}`, role: kind === 'bad' ? 'alert' : 'status' },
    el('p', {}, message),
    el('button', { type: 'button', 'aria-label': 'Dismiss', onclick: () => node.remove() }, icon('close')));
  host.append(node);
  setTimeout(() => node.remove(), kind === 'bad' ? 9000 : 5000);
}

export function ask({ title, body, confirm = 'Confirm', danger = false, fields = [] }) {
  return new Promise((resolve) => {
    const dialog = el('dialog', { 'aria-label': title });
    const inputs = fields.map((f) => {
      let input;
      if (f.type === 'select') {
        input = el('select', { name: f.name }, f.options.map(([v, l]) => el('option', { value: v, selected: String(v) === String(f.value) }, l)));
      } else if (f.type === 'checks') {
        input = el('div', { class: 'checks', style: { display: 'flex', gap: '16px', flexWrap: 'wrap' } },
          f.options.map(([v, l, on]) => el('label', { class: 'switch' }, el('input', { type: 'checkbox', name: f.name, value: v, checked: on }), l)));
      } else if (f.type === 'textarea') {
        input = el('textarea', { name: f.name, required: f.required }, f.value || '');
      } else {
        input = el('input', { name: f.name, type: f.type || 'text', value: f.value ?? '', required: f.required, autocomplete: f.autocomplete || 'off', min: f.min, max: f.max });
      }
      return el('label', { class: 'field' }, el('span', {}, f.label), input, f.help ? el('small', {}, f.help) : null);
    });
    const form = el('form', { method: 'dialog' },
      el('div', { class: 'dialog-body' }, el('h2', {}, title), body ? el('p', {}, body) : null, inputs),
      el('div', { class: 'dialog-actions' },
        el('button', { type: 'button', class: 'btn quiet', onclick: () => dialog.close('cancel') }, 'Cancel'),
        el('button', { type: 'submit', class: `btn ${danger ? 'danger' : 'primary'}`, value: 'ok' }, confirm)));
    dialog.append(form);
    document.body.append(dialog);
    dialog.addEventListener('close', () => {
      const ok = dialog.returnValue === 'ok';
      const values = {};
      if (ok) {
        for (const f of fields) {
          if (f.type === 'checks') values[f.name] = [...form.querySelectorAll(`input[name="${f.name}"]:checked`)].map((i) => i.value);
          else values[f.name] = form.elements[f.name].value;
        }
      }
      dialog.remove();
      resolve(ok ? values : null);
    });
    dialog.showModal();
    (form.querySelector('input, select, textarea') || form.querySelector('button[type=submit]')).focus();
  });
}
