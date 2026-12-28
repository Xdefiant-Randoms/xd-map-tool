const HEADER_BYTES = 56;
const CELL = 8;
const BIG_TRIANGLE_CELLS = 4096;

let cached = null;

export async function loadCollision(uid, onProgress, signal) {
  if (cached?.uid === uid) return cached.buffer;
  cached = null;
  const response = await fetch(`/api/admin/world/collision?map=${encodeURIComponent(uid)}`, { credentials: 'same-origin', signal });
  if (!response.ok) {
    if (response.status === 401) window.dispatchEvent(new CustomEvent('xd:signed-out'));
    let message = '';
    try { message = (await response.json()).error; } catch { }
    throw new Error(message || `Collision download failed (${response.status}).`);
  }
  const total = Number(response.headers.get('x-decoded-length')) || Number(response.headers.get('content-length')) || 0;
  const reader = response.body.getReader();
  const chunks = [];
  let received = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    chunks.push(value);
    received += value.byteLength;
    onProgress?.(received, total);
  }
  const bytes = new Uint8Array(received);
  let offset = 0;
  for (const chunk of chunks) { bytes.set(chunk, offset); offset += chunk.byteLength; }
  cached = { uid, buffer: bytes.buffer };
  return bytes.buffer;
}

export function parseXdcol(buffer) {
  const view = new DataView(buffer);
  const magic = buffer.byteLength >= 4 ? String.fromCharCode(...new Uint8Array(buffer, 0, 4)) : '';
  if (buffer.byteLength < HEADER_BYTES || magic !== 'XDCL' || view.getUint32(4, true) !== 1) {
    throw new Error('The server sent something that is not a version 1 .xdcol bake.');
  }
  const vertexCount = view.getUint32(48, true);
  const triangleCount = view.getUint32(52, true);
  const indexOffset = HEADER_BYTES + vertexCount * 12;
  const flagOffset = indexOffset + triangleCount * 12;
  if (buffer.byteLength < flagOffset + triangleCount) throw new Error('The collision bake is truncated.');
  const bounds = [0, 1, 2, 3, 4, 5].map((i) => view.getFloat32(24 + i * 4, true));
  return {
    vertexCount,
    triangleCount,
    bounds,
    positions: new Float32Array(buffer, HEADER_BYTES, vertexCount * 3),
    indices: new Uint32Array(buffer, indexOffset, triangleCount * 3),
    flags: new Uint8Array(buffer, flagOffset, triangleCount),
  };
}

export function boxContains(shape, x, y, z) {
  const c = Math.cos(shape.yaw), s = Math.sin(shape.yaw);
  const dx = x - shape.c[0], dz = z - shape.c[2];
  return Math.abs(dx * c - dz * s) <= shape.h[0] && Math.abs(y - shape.c[1]) <= shape.h[1]
    && Math.abs(dx * s + dz * c) <= shape.h[2];
}

export function boxCorners(shape) {
  const c = Math.cos(shape.yaw), s = Math.sin(shape.yaw);
  const out = [];
  for (let i = 0; i < 8; i++) {
    const x = i & 1 ? shape.h[0] : -shape.h[0];
    const y = i & 2 ? shape.h[1] : -shape.h[1];
    const z = i & 4 ? shape.h[2] : -shape.h[2];
    out.push([shape.c[0] + x * c + z * s, shape.c[1] + y, shape.c[2] - x * s + z * c]);
  }
  return out;
}

export function boxBounds(shape) {
  const c = Math.abs(Math.cos(shape.yaw)), s = Math.abs(Math.sin(shape.yaw));
  const reach = [shape.h[0] * c + shape.h[2] * s, shape.h[1], shape.h[0] * s + shape.h[2] * c];
  return [shape.c.map((v, i) => v - reach[i]), shape.c.map((v, i) => v + reach[i])];
}

export function buildCollisionIndex(parsed) {
  const { positions: p, indices: ix, triangleCount } = parsed;
  const [bx0, , bz0, bx1, , bz1] = parsed.bounds;
  const cols = Math.max(1, Math.ceil((bx1 - bx0) / CELL) + 1);
  const rows = Math.max(1, Math.ceil((bz1 - bz0) / CELL) + 1);
  const cellOf = (x, z) => [Math.min(cols - 1, Math.max(0, Math.floor((x - bx0) / CELL))),
    Math.min(rows - 1, Math.max(0, Math.floor((z - bz0) / CELL)))];
  const counts = new Uint32Array(cols * rows + 1);
  const big = [];
  const range = new Int32Array(4);
  const spanOf = (t) => {
    const a = ix[t * 3] * 3, b = ix[t * 3 + 1] * 3, c = ix[t * 3 + 2] * 3;
    const [c0, r0] = cellOf(Math.min(p[a], p[b], p[c]), Math.min(p[a + 2], p[b + 2], p[c + 2]));
    const [c1, r1] = cellOf(Math.max(p[a], p[b], p[c]), Math.max(p[a + 2], p[b + 2], p[c + 2]));
    range[0] = c0; range[1] = r0; range[2] = c1; range[3] = r1;
    return (c1 - c0 + 1) * (r1 - r0 + 1);
  };
  for (let t = 0; t < triangleCount; t++) {
    if (spanOf(t) > BIG_TRIANGLE_CELLS) { big.push(t); continue; }
    for (let r = range[1]; r <= range[3]; r++) for (let c = range[0]; c <= range[2]; c++) counts[r * cols + c + 1]++;
  }
  for (let i = 1; i < counts.length; i++) counts[i] += counts[i - 1];
  const cells = new Uint32Array(counts[counts.length - 1]);
  const fill = counts.slice(0, cols * rows);
  for (let t = 0; t < triangleCount; t++) {
    if (spanOf(t) > BIG_TRIANGLE_CELLS) continue;
    for (let r = range[1]; r <= range[3]; r++) for (let c = range[0]; c <= range[2]; c++) cells[fill[r * cols + c]++] = t;
  }
  const bigList = Uint32Array.from(big);

  function forCell(c, r, visit) {
    const k = r * cols + c;
    for (let i = counts[k]; i < counts[k + 1]; i++) visit(cells[i]);
  }

  function vertex(t, k) {
    const v = ix[t * 3 + k] * 3;
    return [p[v], p[v + 1], p[v + 2]];
  }

  function heightsAt(x, z) {
    const out = [];
    const visit = (t) => {
      const [a, b, c] = [vertex(t, 0), vertex(t, 1), vertex(t, 2)];
      const d = (b[2] - c[2]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[2] - c[2]);
      if (Math.abs(d) < 1e-9) return;
      const u = ((b[2] - c[2]) * (x - c[0]) + (c[0] - b[0]) * (z - c[2])) / d;
      const v = ((c[2] - a[2]) * (x - c[0]) + (a[0] - c[0]) * (z - c[2])) / d;
      if (u < -1e-6 || v < -1e-6 || u + v > 1 + 1e-6) return;
      out.push(u * a[1] + v * b[1] + (1 - u - v) * c[1]);
    };
    const [c, r] = cellOf(x, z);
    forCell(c, r, visit);
    bigList.forEach(visit);
    return out;
  }

  function heightAt(x, z, near) {
    const heights = heightsAt(x, z);
    if (!heights.length) return null;
    let below = -Infinity, above = Infinity;
    for (const h of heights) {
      if (h <= near + 1.2) below = Math.max(below, h);
      else above = Math.min(above, h);
    }
    return below > -Infinity ? below : above;
  }

  function hitTriangle(t, o, d, maxT) {
    const [a, b, c] = [vertex(t, 0), vertex(t, 1), vertex(t, 2)];
    const e1 = [b[0] - a[0], b[1] - a[1], b[2] - a[2]], e2 = [c[0] - a[0], c[1] - a[1], c[2] - a[2]];
    const h = [d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0]];
    const det = e1[0] * h[0] + e1[1] * h[1] + e1[2] * h[2];
    if (Math.abs(det) < 1e-9) return -1;
    const inv = 1 / det;
    const s = [o[0] - a[0], o[1] - a[1], o[2] - a[2]];
    const u = inv * (s[0] * h[0] + s[1] * h[1] + s[2] * h[2]);
    if (u < 0 || u > 1) return -1;
    const q = [s[1] * e1[2] - s[2] * e1[1], s[2] * e1[0] - s[0] * e1[2], s[0] * e1[1] - s[1] * e1[0]];
    const v = inv * (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]);
    if (v < 0 || u + v > 1) return -1;
    const t2 = inv * (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]);
    return t2 > 1e-4 && t2 < maxT ? t2 : -1;
  }

  function raycast(o, d, maxT = 20000) {
    let best = maxT, triangle = -1;
    const test = (t) => { const hit = hitTriangle(t, o, d, best); if (hit >= 0) { best = hit; triangle = t; } };
    bigList.forEach(test);
    let t0 = 0, t1 = maxT;
    for (const [axis, lo, hi] of [[0, bx0, bx0 + cols * CELL], [2, bz0, bz0 + rows * CELL]]) {
      if (Math.abs(d[axis]) < 1e-12) { if (o[axis] < lo || o[axis] > hi) return triangle >= 0 ? result() : null; continue; }
      let a = (lo - o[axis]) / d[axis], b = (hi - o[axis]) / d[axis];
      if (a > b) [a, b] = [b, a];
      t0 = Math.max(t0, a); t1 = Math.min(t1, b);
    }
    if (t0 <= t1) {
      const start = [o[0] + d[0] * t0, o[2] + d[2] * t0];
      let [c, r] = cellOf(start[0], start[1]);
      const stepC = d[0] > 0 ? 1 : -1, stepR = d[2] > 0 ? 1 : -1;
      const next = (value, base, step, dir, origin) => (Math.abs(dir) < 1e-12 ? Infinity
        : ((base + (step > 0 ? value + 1 : value) * CELL) - origin) / dir);
      let tC = next(c, bx0, stepC, d[0], o[0]), tR = next(r, bz0, stepR, d[2], o[2]);
      const dC = Math.abs(d[0]) < 1e-12 ? Infinity : CELL / Math.abs(d[0]);
      const dR = Math.abs(d[2]) < 1e-12 ? Infinity : CELL / Math.abs(d[2]);
      for (let guard = 0; guard < cols + rows + 4; guard++) {
        forCell(c, r, test);
        const exit = Math.min(tC, tR);
        if (triangle >= 0 && best <= exit + 1e-6) break;
        if (tC < tR) { c += stepC; tC += dC; } else { r += stepR; tR += dR; }
        if (exit > t1 || c < 0 || r < 0 || c >= cols || r >= rows) break;
      }
    }
    return triangle >= 0 ? result() : null;

    function result() {
      return { t: best, triangle, point: [o[0] + d[0] * best, o[1] + d[1] * best, o[2] + d[2] * best] };
    }
  }

  function trianglesInBox(shape) {
    const [lo, hi] = boxBounds(shape);
    const out = [];
    const [c0, r0] = cellOf(lo[0], lo[2]);
    const [c1, r1] = cellOf(hi[0], hi[2]);
    const consider = (t, c, r) => {
      const a = ix[t * 3] * 3, b = ix[t * 3 + 1] * 3, cc = ix[t * 3 + 2] * 3;
      const x = (p[a] + p[b] + p[cc]) / 3, y = (p[a + 1] + p[b + 1] + p[cc + 1]) / 3, z = (p[a + 2] + p[b + 2] + p[cc + 2]) / 3;
      if (c !== undefined) {
        const [hc, hr] = cellOf(x, z);
        if (hc !== c || hr !== r) return;
      }
      if (boxContains(shape, x, y, z)) out.push(t);
    };
    for (let r = r0; r <= r1; r++) for (let c = c0; c <= c1; c++) forCell(c, r, (t) => consider(t, c, r));
    bigList.forEach((t) => consider(t));
    return out;
  }

  return { heightAt, heightsAt, raycast, trianglesInBox, triangleCount };
}
