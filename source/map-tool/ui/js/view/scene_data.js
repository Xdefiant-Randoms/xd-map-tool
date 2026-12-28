export function parseSceneMesh(buffer) {
  const view = new DataView(buffer);
  if (String.fromCharCode(...new Uint8Array(buffer, 0, 4)) !== 'XMTS') throw new Error('bad scene mesh');
  const decoder = new TextDecoder();
  let offset = 8;
  const count = view.getUint32(offset, true); offset += 4;
  const batches = [];
  for (let b = 0; b < count; b++) {
    const nameLength = view.getUint32(offset, true); offset += 4;
    const name = decoder.decode(new Uint8Array(buffer, offset, nameLength));
    offset = (offset + nameLength + 3) & ~3;
    const vertices = view.getUint32(offset, true); offset += 4;
    const indexCount = view.getUint32(offset, true); offset += 4;
    const positions = new Float32Array(buffer, offset, vertices * 3); offset += vertices * 12;
    const normals = new Float32Array(buffer, offset, vertices * 3); offset += vertices * 12;
    const uvs = new Float32Array(buffer, offset, vertices * 2); offset += vertices * 8;
    const colors = new Uint8Array(buffer, offset, vertices * 4); offset = (offset + vertices * 4 + 3) & ~3;
    const indices = new Uint32Array(buffer, offset, indexCount); offset += indexCount * 4;
    batches.push({ name, positions, normals, uvs, colors, indices });
  }
  return batches;
}

export function parseSceneModels(buffer) {
  const view = new DataView(buffer);
  const decoder = new TextDecoder();
  let offset = 8;
  const readString = () => {
    const length = view.getUint32(offset, true); offset += 4;
    const text = decoder.decode(new Uint8Array(buffer, offset, length));
    offset = (offset + length + 3) & ~3;
    return text;
  };
  const count = view.getUint32(offset, true); offset += 4;
  const models = [];
  for (let m = 0; m < count; m++) {
    const name = readString();
    const meshCount = view.getUint32(offset, true); offset += 4;
    const meshes = [];
    for (let i = 0; i < meshCount; i++) {
      const material = readString();
      const vertices = view.getUint32(offset, true); offset += 4;
      const indexCount = view.getUint32(offset, true); offset += 4;
      const positions = new Float32Array(buffer, offset, vertices * 3); offset += vertices * 12;
      const normals = new Float32Array(buffer, offset, vertices * 3); offset += vertices * 12;
      const uvs = new Float32Array(buffer, offset, vertices * 2); offset += vertices * 8;
      const colors = new Uint8Array(buffer, offset, vertices * 4); offset = (offset + vertices * 4 + 3) & ~3;
      const indices = new Uint32Array(buffer, offset, indexCount); offset += indexCount * 4;
      meshes.push({ material, positions, normals, uvs, colors, indices });
    }
    const instances = view.getUint32(offset, true); offset += 4;
    const matrices = new Float32Array(buffer, offset, instances * 12); offset += instances * 48;
    models.push({ name, meshes, matrices });
  }
  return models;
}

export function parseXdcol(buffer) {
  const view = new DataView(buffer);
  const vertexCount = view.getUint32(48, true);
  const triangleCount = view.getUint32(52, true);
  const positions = new Float32Array(buffer, 56, vertexCount * 3);
  const indices = new Uint32Array(buffer, 56 + vertexCount * 12, triangleCount * 3);
  const flags = new Uint8Array(buffer, 56 + vertexCount * 12 + triangleCount * 12, triangleCount);
  return { positions, indices, flags };
}
