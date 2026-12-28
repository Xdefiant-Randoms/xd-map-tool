import { el, clear } from '../core/dom.js';

export default {
  id: 'home',
  title: 'Home',
  icon: '⌂',
  layout: 'full',

  mount(node, ctx) {
    this.status = el('div', { class: 'home-status' });
    node.append(el('div', { class: 'home' },
      el('section', { class: 'home-hero' },
        el('span', { class: 'tag' }, 'XDefiant Map Tool'),
        el('h1', {}, 'Bring CoD maps into XDefiant'),
        el('p', { class: 'lead' }, 'Import a Call of Duty map source, set up spawns, objectives, collision, bot waypoints and lighting, then build an .xdmap package your dedicated server can host.'),
        el('div', { class: 'button-row' },
          el('a', { class: 'btn primary big', href: '#/import' }, 'Import a map'),
          el('button', { type: 'button', class: 'btn big', onclick: () => document.getElementById('btn-help').click() }, 'Shortcuts & help'))),
      this.status,
      el('section', { class: 'home-steps' },
        step('1', 'Import', 'Pick the folder that holds map_source/ and raw/, choose a map and load it. Brushes, patches, prefabs, models, textures and the skybox come in automatically.', '#/import'),
        step('2', 'Make it playable', 'Spawns come over from the CoD map. Check them per team and mode, add Domination points or a payload path, kill volumes, and generate bot waypoints.', '#/gameplay'),
        step('3', 'Validate and build', 'The checklist points at anything missing. Build writes one .xdmap file with collision, spawns, objectives, waypoints and lighting.', '#/validate')),
      el('section', { class: 'home-grid' },
        card('Collision', 'See exactly what blocks bullets and players, override any material, drop invisible blockers.', '#/collision'),
        card('Materials', 'Every CoD material with a preview. Hide junk surfaces, fix blend modes.', '#/materials'),
        card('Models', 'Browse the pack\'s models and place extra props.', '#/models'),
        card('Lighting', 'Time of day, sun, sky, fog and exposure, live in the viewport.', '#/lighting'),
        card('XDefiant maps', 'Browse retail XDefiant maps in the same viewer for reference.', '#/xdefiant'),
        card('Log', 'Everything the tool did, including import warnings.', '#/log'))));
  },

  show(ctx) {
    const state = ctx.state;
    clear(this.status);
    if (state?.scene) {
      this.status.append(el('div', { class: 'panel status-card' },
        el('b', {}, state.scene.name), ' is loaded',
        state.projectDirty ? el('span', { class: 'warn' }, ' · unsaved changes') : null,
        el('div', { class: 'button-row' }, el('a', { class: 'btn', href: '#/gameplay' }, 'Continue editing'), el('a', { class: 'btn', href: '#/build' }, 'Build'))));
    } else {
      ctx.api('tool/state').then((s) => {
        if (s.pack) {
          this.status.append(el('div', { class: 'panel status-card' }, 'Last pack: ', el('span', { class: 'mono' }, s.pack),
            s.lastMap ? el('div', { class: 'button-row' }, el('button', {
              type: 'button', class: 'btn primary', onclick: () => { ctx.goto('import'); ctx.loadMap(s.lastMap).catch((e) => ctx.toast(e.message, 'error')); },
            }, `Open ${s.lastMap}`)) : null));
        }
      }).catch(() => {});
    }
  },
};

function step(number, title, text, href) {
  return el('a', { class: 'home-step', href }, el('span', { class: 'step-number' }, number), el('h3', {}, title), el('p', {}, text));
}

function card(title, text, href) {
  return el('a', { class: 'home-card', href }, el('h3', {}, title), el('p', {}, text));
}
