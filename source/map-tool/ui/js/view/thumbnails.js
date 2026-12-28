const cache = new Map();

function rgb565(c) {
  return [((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63, (c & 31) * 255 / 31];
}

function decodeBlockColour(view, offset, out, ox, oy, width, dxt1) {
  const c0 = view.getUint16(offset, true);
  const c1 = view.getUint16(offset + 2, true);
  const p0 = rgb565(c0);
  const p1 = rgb565(c1);
  const palette = [p0, p1];
  if (!dxt1 || c0 > c1) {
    palette.push(p0.map((v, i) => (2 * v + p1[i]) / 3), p0.map((v, i) => (v + 2 * p1[i]) / 3));
  } else {
    palette.push(p0.map((v, i) => (v + p1[i]) / 2), [0, 0, 0]);
  }
  const bits = view.getUint32(offset + 4, true);
  for (let i = 0; i < 16; i++) {
    const colour = palette[(bits >> (i * 2)) & 3];
    const x = ox + (i & 3);
    const y = oy + (i >> 2);
    const o = (y * width + x) * 4;
    out[o] = colour[0];
    out[o + 1] = colour[1];
    out[o + 2] = colour[2];
    out[o + 3] = 255;
  }
}

function decode(buffer) {
  if (new Uint8Array(buffer, 0, 4).every((b, i) => b === [0x89, 0x50, 0x4e, 0x47][i])) {
    return URL.createObjectURL(new Blob([buffer], { type: 'image/png' }));
  }
  const view = new DataView(buffer);
  const format = view.getUint8(4);
  const usage = view.getUint8(5);
  const width = view.getUint16(6, true);
  const height = view.getUint16(8, true);
  if (![11, 12, 13].includes(format) || usage & 0x04) return null;
  const blockBytes = format === 11 ? 8 : 16;
  const levels = usage & 0x02 ? 1 : Math.floor(Math.log2(Math.max(width, height))) + 1;
  let level = 0;
  while (level < levels - 1 && Math.max(width >> level, height >> level) > 128) level++;
  let end = buffer.byteLength;
  let offset = 0;
  let w = width;
  let h = height;
  for (let l = 0; l <= level; l++) {
    w = Math.max(1, width >> l);
    h = Math.max(1, height >> l);
    const bytes = Math.max(1, Math.ceil(w / 4)) * Math.max(1, Math.ceil(h / 4)) * blockBytes;
    offset = end - bytes;
    end = offset;
  }
  const bw = Math.max(4, Math.ceil(w / 4) * 4);
  const bh = Math.max(4, Math.ceil(h / 4) * 4);
  const pixels = new Uint8ClampedArray(bw * bh * 4);
  let o = offset;
  for (let by = 0; by < bh; by += 4) {
    for (let bx = 0; bx < bw; bx += 4) {
      decodeBlockColour(view, o + (blockBytes === 16 ? 8 : 0), pixels, bx, by, bw, format === 11);
      o += blockBytes;
    }
  }
  const canvas = document.createElement('canvas');
  canvas.width = bw;
  canvas.height = bh;
  canvas.getContext('2d').putImageData(new ImageData(pixels, bw, bh), 0, 0);
  return canvas.toDataURL('image/png');
}

export function thumbnail(stem) {
  if (!stem) return Promise.resolve(null);
  if (!cache.has(stem)) {
    cache.set(stem, fetch(`/api/tool/image?name=${encodeURIComponent(stem)}`)
      .then((r) => (r.ok ? r.arrayBuffer() : null))
      .then((buffer) => (buffer ? decode(buffer) : null))
      .catch(() => null));
  }
  return cache.get(stem);
}
