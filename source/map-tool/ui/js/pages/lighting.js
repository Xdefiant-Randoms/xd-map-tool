import { el, section, hint } from '../core/dom.js';
import { sliderField, colourField, button, buttonRow } from '../ui/widgets.js';

const PRESETS = [
  { id: 'midday', label: 'Midday', l: { hour: 12, sunAzimuth: 150, sunElevation: 68, sunIntensity: 2.6, sunColor: [1, 0.97, 0.9], ambient: 1.15, fogDensity: 0, exposure: 1 } },
  { id: 'afternoon', label: 'Afternoon', l: { hour: 15, sunAzimuth: 225, sunElevation: 42, sunIntensity: 2.3, sunColor: [1, 0.93, 0.82], ambient: 1.05, fogDensity: 0.002, exposure: 1 } },
  { id: 'golden', label: 'Golden hour', l: { hour: 18.5, sunAzimuth: 280, sunElevation: 12, sunIntensity: 2.0, sunColor: [1, 0.72, 0.45], ambient: 0.8, fogDensity: 0.004, fogColor: [0.95, 0.75, 0.55], exposure: 1.1 } },
  { id: 'overcast', label: 'Overcast', l: { hour: 13, sunAzimuth: 160, sunElevation: 55, sunIntensity: 0.9, sunColor: [0.9, 0.92, 0.95], ambient: 1.5, fogDensity: 0.006, fogColor: [0.72, 0.75, 0.78], exposure: 1.05 } },
  { id: 'dusk', label: 'Dusk', l: { hour: 20, sunAzimuth: 295, sunElevation: 4, sunIntensity: 1.0, sunColor: [0.95, 0.55, 0.45], ambient: 0.55, fogDensity: 0.006, fogColor: [0.45, 0.4, 0.5], exposure: 1.3 } },
  { id: 'night', label: 'Night', l: { hour: 0, sunAzimuth: 200, sunElevation: 40, sunIntensity: 0.35, sunColor: [0.6, 0.7, 1], ambient: 0.35, fogDensity: 0.004, fogColor: [0.1, 0.12, 0.18], exposure: 1.6 } },
];

export default {
  id: 'lighting',
  title: 'Lighting',
  icon: '☀',
  tip: 'Time of day, sun, fog and exposure',

  mount(node, ctx) {
    this.ctx = ctx;
    this.body = el('div');
    node.append(
      el('h2', { class: 'dock-title' }, 'Lighting'),
      hint('Sets the look in the viewport and the lighting the package asks the game for. XDefiant environment presets from the game files come next.'),
      section('Presets', el('div', { class: 'preset-grid' }, PRESETS.map((preset) => button(preset.label, () => this.apply(preset))))),
      this.body);
    ctx.store.on((p, reason) => { if (reason !== 'change') this.render(); });
    this.render();
  },

  show() {
    this.render();
  },

  apply(preset) {
    this.ctx.store.change(`Lighting: ${preset.label}`, (p) => {
      p.lighting = { ...p.lighting, ...preset.l, preset: preset.id };
    });
    this.render();
  },

  sunForHour(hour) {
    const day = hour >= 6 && hour <= 18;
    if (day) {
      const t = (hour - 6) / 12;
      return { sunAzimuth: 90 + t * 180, sunElevation: Math.max(2, Math.sin(t * Math.PI) * 70), sunIntensity: 0.9 + Math.sin(t * Math.PI) * 1.8, sunColor: t < 0.12 || t > 0.88 ? [1, 0.7, 0.45] : [1, 0.95, 0.86] };
    }
    return { sunAzimuth: 200, sunElevation: 45, sunIntensity: 0.35, sunColor: [0.6, 0.7, 1] };
  },

  preview(key, value) {
    const l = { ...this.ctx.store.project.lighting, [key]: value, ...(key === 'hour' ? this.sunForHour(value) : {}) };
    this.ctx.view.setLighting(l);
  },

  commit(key, value, label) {
    this.ctx.store.change(label, (p) => {
      p.lighting[key] = value;
      if (key === 'hour') Object.assign(p.lighting, this.sunForHour(value));
      p.lighting.preset = 'custom';
    });
    if (key === 'hour') this.render();
  },

  render() {
    this.body.replaceChildren();
    const l = this.ctx.store.project?.lighting;
    if (!l) {
      this.body.append(el('p', { class: 'faint' }, 'Load a map first.'));
      return;
    }
    const slider = (label, key, min, max, step, unit) => sliderField(label, l[key] ?? 0, (v) => this.commit(key, v, `Lighting: ${label}`),
      { min, max, step, unit, onInput: (v) => this.preview(key, v) });
    this.body.append(
      section('Sun',
        slider('Time of day', 'hour', 0, 24, 0.25, ' h'),
        slider('Direction', 'sunAzimuth', 0, 360, 1, '°'),
        slider('Height', 'sunElevation', -10, 90, 1, '°'),
        slider('Strength', 'sunIntensity', 0, 6, 0.05, ''),
        colourField('Colour', l.sunColor, (v) => this.commit('sunColor', v, 'Lighting: sun colour'), { onInput: (v) => this.preview('sunColor', v) })),
      section('Atmosphere',
        slider('Ambient', 'ambient', 0, 3, 0.05, ''),
        slider('Fog density', 'fogDensity', 0, 0.03, 0.0005, ''),
        colourField('Fog colour', l.fogColor, (v) => this.commit('fogColor', v, 'Lighting: fog colour'), { onInput: (v) => this.preview('fogColor', v) }),
        slider('Exposure', 'exposure', 0.3, 3, 0.05, '')),
      buttonRow(button('Reset to midday', () => this.apply(PRESETS[0]))));
  },
};
