export function createNativeView(view) {
  const host = document.getElementById('viewport');
  const bar = document.getElementById('viewport-bar');
  const modal = document.getElementById('modal');
  const post = (message) => window.chrome?.webview?.postMessage(JSON.stringify({ action: message }));
  let enabled = false;
  let shown = false;
  let lastRect = '';

  function covered() {
    if (host.offsetParent === null) return true;
    if (modal && !modal.hidden) return true;
    return !!document.querySelector('.help-overlay:not([hidden]), .modal-backdrop:not([hidden])');
  }

  function update() {
    const want = enabled && !covered();
    if (want) {
      const r = host.getBoundingClientRect();
      const top = Math.max(r.top, bar.getBoundingClientRect().bottom + 6);
      const dpr = window.devicePixelRatio || 1;
      const rect = [r.left, top, r.width, r.bottom - top].map((v) => Math.round(v * dpr)).join(',');
      if (rect !== lastRect) {
        post(`native.rect:${rect}`);
        lastRect = rect;
      }
    }
    if (want !== shown) {
      if (want) syncCamera();
      post(`native.show:${want ? 1 : 0}`);
      shown = want;
    }
  }

  function syncCamera() {
    const eye = view.camera.position;
    const target = view.orbit.target;
    post(`native.camera:${[eye.x, eye.y, eye.z, target.x, target.y, target.z].map((v) => v.toFixed(3)).join(',')}`);
  }

  function setLighting(l) {
    if (!l) return;
    const c = l.sunColor ?? [1, 0.95, 0.86];
    post(`native.light:${[l.sunAzimuth ?? 135, l.sunElevation ?? 50, l.sunIntensity ?? 2.2, c[0], c[1], c[2], l.ambient ?? 1.1, l.exposure ?? 1, l.fogDensity ?? 0].join(',')}`);
  }

  function setEnabled(on) {
    enabled = on;
    lastRect = '';
    view.setPaused(on);
    update();
  }

  new ResizeObserver(update).observe(host);
  window.addEventListener('resize', update);
  setInterval(update, 250);

  return {
    get enabled() { return enabled; },
    available: !!window.chrome?.webview,
    setEnabled,
    setLighting,
    setDetail: (value) => post(`native.detail:${value}`),
    reload: () => { if (enabled) post('native.load'); },
  };
}
