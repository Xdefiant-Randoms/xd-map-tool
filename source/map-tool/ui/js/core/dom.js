export function el(tag, attributes = {}, ...children) {
  const node = document.createElement(tag);
  for (const [key, value] of Object.entries(attributes ?? {})) {
    if (value === undefined || value === null || value === false) continue;
    if (key === 'class') node.className = value;
    else if (key === 'style' && typeof value === 'object') Object.assign(node.style, value);
    else if (key.startsWith('on') && typeof value === 'function') node.addEventListener(key.slice(2), value);
    else if (key === 'dataset') Object.assign(node.dataset, value);
    else if (value === true) node.setAttribute(key, '');
    else node.setAttribute(key, value);
  }
  for (const child of children.flat(Infinity)) {
    if (child === null || child === undefined || child === false) continue;
    node.append(child instanceof Node ? child : document.createTextNode(String(child)));
  }
  return node;
}

export function clear(node) {
  node.replaceChildren();
  return node;
}

export function toast(text, kind = '') {
  const node = el('div', { class: `toast ${kind}` }, text);
  document.getElementById('toasts').append(node);
  setTimeout(() => node.classList.add('leaving'), kind === 'error' ? 7000 : 3500);
  setTimeout(() => node.remove(), kind === 'error' ? 7400 : 3900);
}

export function section(title, ...children) {
  const body = el('div', { class: 'section-body' }, ...children);
  const head = el('button', { class: 'section-head', type: 'button' }, el('span', {}, title), el('span', { class: 'chev' }, '▾'));
  const node = el('section', { class: 'dock-section' }, head, body);
  head.addEventListener('click', () => node.classList.toggle('collapsed'));
  return node;
}

export function hint(text) {
  return el('p', { class: 'hint' }, text);
}

export function formatCount(n) {
  return (n ?? 0).toLocaleString();
}

export function formatBytes(n) {
  if (n >= 1048576) return `${(n / 1048576).toFixed(1)} MB`;
  if (n >= 1024) return `${(n / 1024).toFixed(0)} KB`;
  return `${n} B`;
}
