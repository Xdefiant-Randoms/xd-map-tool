import { createMapPage } from '../admin/map_workspace.js';

export default {
  id: 'xdefiant',
  title: 'XDefiant',
  icon: '◈',
  tip: 'Browse retail XDefiant maps',
  layout: 'full',
  separator: true,

  mount(node) {
    const style = document.createElement('link');
    style.rel = 'stylesheet';
    style.href = 'css/admin.css';
    document.head.append(style);
    const root = document.createElement('div');
    root.className = 'xd';
    node.append(root);
    createMapPage('viewer', { id: 'map', title: 'XDefiant maps', icon: 'map', group: 'World' }).render(root);
  },
};
