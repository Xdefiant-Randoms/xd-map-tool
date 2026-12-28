import * as THREE from '../vendor/three/three.module.min.js';

const FORMAT_DXT1 = 11;
const FORMAT_DXT3 = 12;
const FORMAT_DXT5 = 13;
const USAGE_NOMIPMAPS = 0x02;
const USAGE_CUBEMAP = 0x04;

export function parseIwi(buffer) {
  const view = new DataView(buffer);
  if (view.getUint8(0) !== 0x49 || view.getUint8(1) !== 0x57 || view.getUint8(2) !== 0x69) throw new Error('not an IWi');
  const format = view.getUint8(4);
  const usage = view.getUint8(5);
  const width = view.getUint16(6, true);
  const height = view.getUint16(8, true);
  const blockBytes = format === FORMAT_DXT1 ? 8 : 16;
  if (![FORMAT_DXT1, FORMAT_DXT3, FORMAT_DXT5].includes(format)) throw new Error(`IWi format ${format} not supported`);
  if (usage & USAGE_CUBEMAP) throw new Error('cubemap');

  const levels = usage & USAGE_NOMIPMAPS ? 1 : Math.floor(Math.log2(Math.max(width, height))) + 1;
  const sizes = [];
  for (let level = 0; level < levels; level++) {
    const w = Math.max(1, width >> level);
    const h = Math.max(1, height >> level);
    sizes.push({ w, h, bytes: Math.max(1, Math.ceil(w / 4)) * Math.max(1, Math.ceil(h / 4)) * blockBytes });
  }
  const mipmaps = [];
  let end = buffer.byteLength;
  for (const size of sizes) {
    const start = end - size.bytes;
    mipmaps.push({ data: new Uint8Array(buffer, start, size.bytes), width: size.w, height: size.h });
    end = start;
  }
  return { format, width, height, mipmaps };
}

export function createMaterialLibrary(renderer) {
  const s3tc = renderer.extensions.get('WEBGL_compressed_texture_s3tc');
  const textures = new Map();
  const materials = new Map();
  let info = {};

  function fallbackColour(name) {
    let hash = 2166136261;
    for (let i = 0; i < name.length; i++) hash = Math.imul(hash ^ name.charCodeAt(i), 16777619);
    return new THREE.Color().setHSL(((hash >>> 0) % 360) / 360, 0.28, 0.55);
  }

  function loadTexture(stem, alpha, data = false) {
    const key = `${data === 'normal' ? 'n' : data ? 'd' : alpha ? 'a' : 'o'}:${stem}`;
    if (!textures.has(key)) {
      textures.set(key, fetch(`/api/tool/image?name=${encodeURIComponent(stem)}`)
        .then((response) => (response.ok ? response.arrayBuffer() : null))
        .then(async (buffer) => {
          if (!buffer) return null;
          if (new Uint8Array(buffer, 0, 4).every((b, i) => b === [0x89, 0x50, 0x4e, 0x47][i])) {
            const cap = data === 'normal' ? 512 : data ? 256 : 1024;
            let bitmap = await createImageBitmap(new Blob([buffer], { type: 'image/png' }), { imageOrientation: 'none', premultiplyAlpha: 'none' });
            if (Math.max(bitmap.width, bitmap.height) > cap) {
              const scale = cap / Math.max(bitmap.width, bitmap.height);
              const full = bitmap;
              bitmap = await createImageBitmap(full, {
                resizeWidth: Math.max(1, Math.round(full.width * scale)), resizeHeight: Math.max(1, Math.round(full.height * scale)),
                resizeQuality: 'high', imageOrientation: 'none', premultiplyAlpha: 'none',
              });
              full.close();
            }
            const texture = new THREE.Texture(bitmap);
            texture.flipY = false;
            texture.wrapS = texture.wrapT = THREE.RepeatWrapping;
            texture.colorSpace = data ? THREE.NoColorSpace : THREE.SRGBColorSpace;
            texture.anisotropy = renderer.capabilities.getMaxAnisotropy();
            texture.generateMipmaps = true;
            texture.minFilter = THREE.LinearMipmapLinearFilter;
            texture.needsUpdate = true;
            return texture;
          }
          if (!s3tc) return null;
          const image = parseIwi(buffer);
          const format = image.format === FORMAT_DXT1
            ? (alpha ? THREE.RGBA_S3TC_DXT1_Format : THREE.RGB_S3TC_DXT1_Format)
            : image.format === FORMAT_DXT3 ? THREE.RGBA_S3TC_DXT3_Format : THREE.RGBA_S3TC_DXT5_Format;
          const texture = new THREE.CompressedTexture(image.mipmaps, image.width, image.height, format);
          texture.wrapS = texture.wrapT = THREE.RepeatWrapping;
          texture.colorSpace = THREE.SRGBColorSpace;
          texture.anisotropy = renderer.capabilities.getMaxAnisotropy();
          texture.minFilter = image.mipmaps.length > 1 ? THREE.LinearMipmapLinearFilter : THREE.LinearFilter;
          texture.needsUpdate = true;
          return texture;
        })
        .catch(() => null));
    }
    return textures.get(key);
  }

  function get(name) {
    if (materials.has(name)) return materials.get(name);
    const meta = info[name] ?? {};
    const blend = meta.blend ?? 'opaque';
    const decal = blend !== 'opaque' || (meta.sortKey ?? 0) >= 12;
    const vertexAlpha = blend === 'blend' && /_blend$/i.test(name);
    let material;
    if (blend === 'multiply' || blend === 'add') {
      material = new THREE.MeshBasicMaterial({
        color: 0xffffff,
        side: THREE.DoubleSide,
        transparent: true,
        depthWrite: false,
        blending: blend === 'add' ? THREE.AdditiveBlending : THREE.CustomBlending,
        blendEquation: THREE.AddEquation,
        blendSrc: THREE.DstColorFactor,
        blendDst: THREE.ZeroFactor,
      });
    } else {
      material = new THREE.MeshStandardMaterial({
        color: meta.hasImage ? 0xffffff : fallbackColour(name),
        roughness: 0.85,
        metalness: 0,
        side: THREE.DoubleSide,
        transparent: blend === 'blend',
        depthWrite: blend !== 'blend',
        alphaTest: blend === 'alphaTest' ? 0.3 : 0,
        alphaToCoverage: blend === 'alphaTest',
        vertexColors: vertexAlpha,
      });
    }
    if ((meta.tint || meta.revealMap || (window.__mapToolDetailMaps && meta.glossMap)) && material.isMeshStandardMaterial) applyCwShading(material, meta);
    const detailMaps = !!window.__mapToolDetailMaps;
    if (detailMaps && meta.normalImage && material.isMeshStandardMaterial && !/identitynormalmap/i.test(meta.normalImage)) {
      loadTexture(meta.normalImage, false, 'normal').then((texture) => {
        if (!texture) return;
        material.normalMap = texture;
        material.normalScale.set(1, -1);
        material.needsUpdate = true;
      });
    }
    if (detailMaps && meta.aoMap && material.isMeshStandardMaterial && !/\$white/i.test(meta.aoMap)) {
      loadTexture(meta.aoMap, false, true).then((texture) => {
        if (!texture) return;
        texture.channel = 0;
        material.aoMap = texture;
        material.needsUpdate = true;
      });
    }
    if ((meta.vertexColour || meta.vertexAlpha || meta.revealMap) && material.isMeshStandardMaterial) {
      material.vertexColors = true;
      material.userData.vertexRgb = !!meta.vertexColour;
    }
    if (meta.alphaScalar !== undefined) material.opacity = meta.alphaScalar;
    if (meta.hidden) material.visible = false;
    if (meta.alphaMap && material.isMeshStandardMaterial) {
      material.transparent = true;
      material.depthWrite = false;
      loadTexture(meta.alphaMap, false, true).then((texture) => {
        if (!texture) return;
        material.alphaMap = texture;
        material.needsUpdate = true;
      });
    }
    if (decal) {
      material.polygonOffset = true;
      material.polygonOffsetFactor = -1;
      material.polygonOffsetUnits = -4;
    }
    material.name = name;
    materials.set(name, material);
    if (meta.hasImage) {
      loadTexture(meta.colorMap, blend !== 'opaque' && blend !== 'multiply' && blend !== 'add').then((texture) => {
        if (!texture) {
          material.color = fallbackColour(name);
          return;
        }
        material.map = texture;
        material.needsUpdate = true;
      });
    }
    return material;
  }

  const whiteMask = new THREE.DataTexture(new Uint8Array([255, 255, 255, 255]), 1, 1);
  whiteMask.needsUpdate = true;
  function applyCwShading(material, meta) {
    const tint = meta.tint ?? [1, 1, 1];
    const reveal = meta.reveal ?? [0.5, 0.01, false];
    const uniforms = {
      tintColor: { value: new THREE.Color().setRGB(tint[0], tint[1], tint[2], THREE.LinearSRGBColorSpace) },
      tintMap: { value: whiteMask },
      revealMap: { value: whiteMask },
      revealParams: { value: new THREE.Vector3(reveal[0], reveal[1], reveal[2] ? 1 : 0) },
    };
    const tintFromAlpha = !!meta.tintFromAlpha;
    const useReveal = !!meta.revealMap;
    material.onBeforeCompile = (shader) => {
      Object.assign(shader.uniforms, uniforms);
      const mask = tintFromAlpha ? 'sampledDiffuseColor.a' : 'texture2D(tintMap, vMapUv).r';
      shader.fragmentShader = [
        'uniform vec3 tintColor;', 'uniform sampler2D tintMap;', 'uniform sampler2D revealMap;', 'uniform vec3 revealParams;',
        'float cwReveal(float R, float v) {',
        '  float t = clamp(v * 0.998 + 0.001, 0.0, 1.0); float u = clamp(1.0 - t, 0.0, 1.0);',
        '  float p = clamp(revealParams.x, 0.0, 1.0); float s = revealParams.y;',
        '  float lo = clamp(u - s * pow(t, p), 0.0, 1.0); float hi = clamp(s * pow(u, p) + u, 0.0, 1.0);',
        '  return clamp((R - lo) / max(hi - lo, 1e-5), 0.0, 1.0);',
        '}',
        shader.fragmentShader,
      ].join('\n')
        .replace('#include <map_fragment>', `#include <map_fragment>
#ifdef USE_MAP
\tdiffuseColor.rgb *= mix(vec3(1.0), tintColor, ${mask});
#else
\tdiffuseColor.rgb *= tintColor;
#endif`)
        .replace('#include <color_fragment>', `#include <color_fragment>
#if defined(USE_MAP) && ${useReveal ? 1 : 0}
\t{
\t\tfloat R = texture2D(revealMap, vMapUv).r;
\t\tR = revealParams.z > 0.5 ? 1.0 - R : R;
#ifdef USE_COLOR_ALPHA
\t\tfloat v = vColor.a;
#else
\t\tfloat v = 1.0;
#endif
\t\tdiffuseColor.a *= cwReveal(R, v);
\t}
#endif`)
        .replace('roughnessFactor *= texelRoughness.g;', useGloss
          ? 'roughnessFactor *= clamp(1.0 - texelRoughness.g, 0.04, 1.0);'
          : 'roughnessFactor *= texelRoughness.g;');
    };
    const useGloss = !!(window.__mapToolDetailMaps && meta.glossMap);
    if (useGloss) {
      material.roughness = 1;
      loadTexture(meta.glossMap, false, true).then((texture) => {
        if (!texture) return;
        material.roughnessMap = texture;
        material.needsUpdate = true;
      });
    }
    material.customProgramCacheKey = () => `cw-${tintFromAlpha ? 'a' : 'm'}${useReveal ? 'r' : ''}${useGloss ? 'g' : ''}`;
    if (meta.tintMap && !tintFromAlpha) {
      loadTexture(meta.tintMap, false, true).then((texture) => {
        if (texture) uniforms.tintMap.value = texture;
      });
    }
    if (useReveal) {
      loadTexture(meta.revealMap, false, true).then((texture) => {
        if (texture) uniforms.revealMap.value = texture;
      });
    }
  }

  function setInfo(next) {
    info = next ?? {};
  }

  async function loadSky(stem) {
    if (!s3tc) return null;
    const response = await fetch(`/api/tool/image?name=${encodeURIComponent(stem)}`);
    if (!response.ok) return null;
    const buffer = await response.arrayBuffer();
    const view = new DataView(buffer);
    const format = view.getUint8(4);
    const width = view.getUint16(6, true);
    const height = view.getUint16(8, true);
    const blockBytes = format === FORMAT_DXT1 ? 8 : 16;
    const faceBytes = Math.ceil(width / 4) * Math.ceil(height / 4) * blockBytes;
    if (28 + faceBytes * 6 > buffer.byteLength) return null;
    const faces = [];
    for (let f = 0; f < 6; f++) faces.push(new Uint8Array(buffer, 28 + f * faceBytes, faceBytes));
    const glFormat = format === FORMAT_DXT1 ? THREE.RGB_S3TC_DXT1_Format
      : format === FORMAT_DXT3 ? THREE.RGBA_S3TC_DXT3_Format : THREE.RGBA_S3TC_DXT5_Format;
    const images = faces.map((data) => ({ width, height, format: glFormat, mipmaps: [{ data, width, height }] }));
    const cube = new THREE.CompressedCubeTexture(images, glFormat);
    cube.colorSpace = THREE.SRGBColorSpace;
    cube.minFilter = THREE.LinearFilter;
    cube.generateMipmaps = false;
    cube.needsUpdate = true;
    return cube;
  }

  function setWireframe(on) {
    for (const material of materials.values()) material.wireframe = on;
  }

  function clear() {
    for (const material of materials.values()) material.dispose();
    materials.clear();
  }

  return { get, setInfo, loadSky, setWireframe, clear, supported: !!s3tc };
}
