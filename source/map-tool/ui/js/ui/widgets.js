import { el } from '../core/dom.js';

function row(label, control, tip) {
  return el('label', { class: 'field-row', title: tip }, el('span', { class: 'field-label' }, label), control);
}

export function numberField(label, value, onChange, { step = 0.1, min, max, unit, tip, onInput } = {}) {
  const input = el('input', { type: 'number', step, min, max, value: Number.isFinite(value) ? round(value) : '' });
  input.addEventListener('change', () => {
    const v = Number(input.value);
    if (Number.isFinite(v)) onChange(clamp(v, min, max));
  });
  if (onInput) input.addEventListener('input', () => Number.isFinite(Number(input.value)) && onInput(Number(input.value)));
  return row(label, unit ? el('span', { class: 'with-unit' }, input, el('i', {}, unit)) : input, tip);
}

export function vec3Field(label, value, onChange, { step = 0.1, tip } = {}) {
  const inputs = [0, 1, 2].map((i) => el('input', { type: 'number', step, value: round(value?.[i] ?? 0), title: 'XYZ'[i] }));
  for (const input of inputs) {
    input.addEventListener('change', () => {
      const next = inputs.map((x) => Number(x.value));
      if (next.every(Number.isFinite)) onChange(next);
    });
  }
  return row(label, el('span', { class: 'vec3' }, inputs), tip);
}

export function textField(label, value, onChange, { placeholder, tip, mono } = {}) {
  const input = el('input', { type: 'text', value: value ?? '', placeholder, class: mono ? 'mono' : '' });
  input.addEventListener('change', () => onChange(input.value));
  return row(label, input, tip);
}

export function selectField(label, options, value, onChange, { tip } = {}) {
  const select = el('select', {}, options.map((o) => el('option', { value: o.value, selected: String(o.value) === String(value) }, o.label)));
  select.addEventListener('change', () => {
    const option = options.find((o) => String(o.value) === select.value);
    onChange(option ? option.value : select.value);
  });
  return row(label, select, tip);
}

export function toggleField(label, value, onChange, { tip } = {}) {
  const input = el('input', { type: 'checkbox', checked: !!value });
  input.addEventListener('change', () => onChange(input.checked));
  return el('label', { class: 'field-row toggle-row', title: tip }, el('span', { class: 'field-label' }, label), el('span', { class: 'tswitch' }, input, el('i')));
}

export function chipsField(label, options, bits, onChange, { tip } = {}) {
  const chips = el('span', { class: 'chips' });
  let current = bits ?? 0;
  for (const option of options) {
    const chip = el('button', { type: 'button', class: `chip${current & option.bit ? ' on' : ''}`, title: option.name }, option.label);
    chip.addEventListener('click', (e) => {
      e.preventDefault();
      current ^= option.bit;
      chip.classList.toggle('on', (current & option.bit) !== 0);
      onChange(current);
    });
    chips.append(chip);
  }
  return row(label, chips, tip);
}

export function sliderField(label, value, onChange, { min = 0, max = 1, step = 0.01, unit = '', tip, onInput } = {}) {
  const output = el('output', {}, `${round(value)}${unit}`);
  const input = el('input', { type: 'range', min, max, step, value });
  input.addEventListener('input', () => {
    output.textContent = `${round(Number(input.value))}${unit}`;
    onInput?.(Number(input.value));
  });
  input.addEventListener('change', () => onChange(Number(input.value)));
  return row(label, el('span', { class: 'slider' }, input, output), tip);
}

export function colourField(label, rgb, onChange, { tip, onInput } = {}) {
  const toHex = (c) => `#${c.map((v) => Math.round(Math.min(1, Math.max(0, v)) * 255).toString(16).padStart(2, '0')).join('')}`;
  const fromHex = (h) => [1, 3, 5].map((i) => parseInt(h.slice(i, i + 2), 16) / 255);
  const input = el('input', { type: 'color', value: toHex(rgb ?? [1, 1, 1]) });
  input.addEventListener('input', () => onInput?.(fromHex(input.value)));
  input.addEventListener('change', () => onChange(fromHex(input.value)));
  return row(label, input, tip);
}

export function buttonRow(...buttons) {
  return el('div', { class: 'button-row' }, buttons);
}

export function button(label, onClick, { kind = '', tip, icon, disabled } = {}) {
  return el('button', { type: 'button', class: `btn ${kind}`, title: tip, onclick: onClick, disabled }, icon ? el('span', { class: 'icon' }, icon) : null, label);
}

function round(v) {
  return Math.round(v * 1000) / 1000;
}

function clamp(v, min, max) {
  if (min !== undefined) v = Math.max(Number(min), v);
  if (max !== undefined) v = Math.min(Number(max), v);
  return v;
}
