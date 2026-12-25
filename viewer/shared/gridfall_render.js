// ===========================================================================
//  GRIDFALL photoreal renderer (WS-8) - viewer/shared/gridfall_render.js
// ---------------------------------------------------------------------------
//  A WebGL2 HDR pipeline written for this project from public techniques:
//
//    shadow map (moonlight key, 2048, 16-tap PCF)
//    depth pre-pass -> SSAO (half res, 12 taps, depth-aware blur)
//    forward PBR into RGBA16F: GGX / Smith-correlated / Schlick, image-based
//      lighting from a CC0 HDRI (SH9 irradiance + GGX-prefiltered radiance +
//      split-sum BRDF table), up to 16 point / spot lights, analytic fog
//      in-scatter, procedural wet materials for the greybox world (concrete,
//      brick, asphalt with puddles and rain ripples, steel, glass, plaster)
//    skinned glTF characters (bone matrices in a float texture), procedural
//      locomotion / aim / death poses on the Biped skeleton, static glTF props
//    rain streaks + splashes, tracers, muzzle / blast light
//    bloom (5-level dual filter) -> ACES filmic tone map -> grade, vignette,
//      grain, edge aberration -> edge anti-aliasing to the canvas
//
//  Nothing here is copied from another engine. Copyright Julian Cassius Subban
//  / JCS Technologies. Third-party ART (not code) is listed in THIRD_PARTY.md.
// ===========================================================================
"use strict";

const GFRender = (() => {
  // ---------------------------------------------------------------- maths --
  const V = {
    sub: (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]],
    add: (a, b) => [a[0] + b[0], a[1] + b[1], a[2] + b[2]],
    scale: (a, s) => [a[0] * s, a[1] * s, a[2] * s],
    dot: (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2],
    len: (a) => Math.hypot(a[0], a[1], a[2]),
    norm: (a) => { const l = Math.hypot(a[0], a[1], a[2]) || 1; return [a[0] / l, a[1] / l, a[2] / l]; },
    cross: (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]],
  };
  // column-major 4x4 (same layout as the studio's M4)
  const M = {
    ident() { const m = new Float32Array(16); m[0] = m[5] = m[10] = m[15] = 1; return m; },
    mul(a, b) {
      const o = new Float32Array(16);
      for (let i = 0; i < 4; i++) for (let j = 0; j < 4; j++) {
        let s = 0;
        for (let k = 0; k < 4; k++) s += a[k * 4 + j] * b[i * 4 + k];
        o[i * 4 + j] = s;
      }
      return o;
    },
    // general 4x4 inverse by Gauss-Jordan elimination with partial pivoting,
    // in doubles on a [m | I] working copy (column-major in and out); a
    // singular matrix gives the identity
    invert(m) {
      const a = Array.from(m, Number), r = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
      const at = (c, row) => c * 4 + row;                      // element (row, c)
      for (let c = 0; c < 4; c++) {
        let piv = c;
        for (let row = c + 1; row < 4; row++) if (Math.abs(a[at(c, row)]) > Math.abs(a[at(c, piv)])) piv = row;
        const p = a[at(c, piv)];
        if (!p || !Number.isFinite(p)) return M.ident();
        if (piv !== c) for (let k = 0; k < 4; k++) {           // swap rows c and piv
          let t = a[at(k, c)]; a[at(k, c)] = a[at(k, piv)]; a[at(k, piv)] = t;
          t = r[at(k, c)]; r[at(k, c)] = r[at(k, piv)]; r[at(k, piv)] = t;
        }
        for (let k = 0; k < 4; k++) { a[at(k, c)] /= p; r[at(k, c)] /= p; }
        for (let row = 0; row < 4; row++) {
          const f = row === c ? 0 : a[at(c, row)];
          if (f) for (let k = 0; k < 4; k++) { a[at(k, row)] -= f * a[at(k, c)]; r[at(k, row)] -= f * r[at(k, c)]; }
        }
      }
      return Float32Array.from(r);
    },
    trs(t, q, s) {
      const [x, y, z, w] = q, m = new Float32Array(16);
      m[0] = (1 - 2 * (y * y + z * z)) * s[0]; m[1] = 2 * (x * y + z * w) * s[0]; m[2] = 2 * (x * z - y * w) * s[0];
      m[4] = 2 * (x * y - z * w) * s[1]; m[5] = (1 - 2 * (x * x + z * z)) * s[1]; m[6] = 2 * (y * z + x * w) * s[1];
      m[8] = 2 * (x * z + y * w) * s[2]; m[9] = 2 * (y * z - x * w) * s[2]; m[10] = (1 - 2 * (x * x + y * y)) * s[2];
      m[12] = t[0]; m[13] = t[1]; m[14] = t[2]; m[15] = 1;
      return m;
    },
    lookAt(eye, c, up) {
      let z = V.norm(V.sub(eye, c)), x = V.norm(V.cross(up, z));
      const y = V.cross(z, x), m = new Float32Array(16);
      m[0] = x[0]; m[1] = y[0]; m[2] = z[0];
      m[4] = x[1]; m[5] = y[1]; m[6] = z[1];
      m[8] = x[2]; m[9] = y[2]; m[10] = z[2];
      m[12] = -V.dot(x, eye); m[13] = -V.dot(y, eye); m[14] = -V.dot(z, eye); m[15] = 1;
      return m;
    },
    ortho(l, r, b, t, n, f) {
      const m = new Float32Array(16);
      m[0] = 2 / (r - l); m[5] = 2 / (t - b); m[10] = -2 / (f - n);
      m[12] = -(r + l) / (r - l); m[13] = -(t + b) / (t - b); m[14] = -(f + n) / (f - n); m[15] = 1;
      return m;
    },
    rotAxis(axis, a) {           // rotation about a unit axis (3x3 in a 4x4)
      const [x, y, z] = axis, c = Math.cos(a), s = Math.sin(a), t = 1 - c, m = M.ident();
      m[0] = t * x * x + c; m[1] = t * x * y + s * z; m[2] = t * x * z - s * y;
      m[4] = t * x * y - s * z; m[5] = t * y * y + c; m[6] = t * y * z + s * x;
      m[8] = t * x * z + s * y; m[9] = t * y * z - s * x; m[10] = t * z * z + c;
      return m;
    },
    rot3(m) { const r = new Float32Array(16); for (const i of [0, 1, 2, 4, 5, 6, 8, 9, 10]) r[i] = m[i]; r[15] = 1; return r; },
    apply(m, p) { return [m[0] * p[0] + m[4] * p[1] + m[8] * p[2] + m[12], m[1] * p[0] + m[5] * p[1] + m[9] * p[2] + m[13], m[2] * p[0] + m[6] * p[1] + m[10] * p[2] + m[14]]; },
  };

  // ----------------------------------------------------------- decoders ---
  function b64(s) {
    if (s instanceof Uint8Array) return s;
    if (typeof atob === "function") {
      const bin = atob(s), out = new Uint8Array(bin.length);
      for (let i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
      return out;
    }
    if (typeof Buffer !== "undefined") return new Uint8Array(Buffer.from(s, "base64"));
    throw new Error("no base64 decoder");
  }

  function parseGlb(bytes) {
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    if (dv.getUint32(0, true) !== 0x46546C67 || dv.getUint32(4, true) !== 2) throw new Error("not a glTF 2.0 binary");
    let off = 12, json = null, bin = null;
    while (off < bytes.byteLength) {
      const n = dv.getUint32(off, true), kind = dv.getUint32(off + 4, true);
      const chunk = bytes.subarray(off + 8, off + 8 + n);
      if (kind === 0x4E4F534A) json = JSON.parse(new TextDecoder().decode(chunk));
      else if (kind === 0x004E4942) bin = chunk;
      off += 8 + n;
    }
    if (!json) throw new Error("glTF without JSON chunk");
    const COMP = { 5126: [Float32Array, 4], 5121: [Uint8Array, 1], 5123: [Uint16Array, 2], 5125: [Uint32Array, 4] };
    const NCOMP = { SCALAR: 1, VEC2: 2, VEC3: 3, VEC4: 4, MAT4: 16 };
    const accessor = (i) => {
      const a = json.accessors[i], v = json.bufferViews[a.bufferView];
      const [T, size] = COMP[a.componentType], n = NCOMP[a.type];
      const start = (v.byteOffset || 0) + (a.byteOffset || 0);
      const stride = v.byteStride || 0;
      if (stride && stride !== n * size) {            // de-interleave
        const out = new T(a.count * n);
        const src = new DataView(bin.buffer, bin.byteOffset + start);
        for (let k = 0; k < a.count; k++) for (let c = 0; c < n; c++) {
          const o = k * stride + c * size;
          out[k * n + c] = size === 4 ? (T === Float32Array ? src.getFloat32(o, true) : src.getUint32(o, true))
            : size === 2 ? src.getUint16(o, true) : src.getUint8(o);
        }
        return { data: out, n, count: a.count, normalized: !!a.normalized, type: a.componentType };
      }
      const copy = bin.slice(start, start + a.count * n * size);
      return { data: new T(copy.buffer, 0, a.count * n), n, count: a.count, normalized: !!a.normalized, type: a.componentType };
    };
    const image = (i) => {
      const im = json.images[i], v = json.bufferViews[im.bufferView];
      return { bytes: bin.slice(v.byteOffset || 0, (v.byteOffset || 0) + v.byteLength), mime: im.mimeType };
    };
    return { json, accessor, image };
  }

  // Radiance .hdr (RGBE, flat or new-style RLE) -> Float32 RGB
  function decodeHdr(bytes) {
    let p = 0;
    const line = () => { let s = ""; while (p < bytes.length && bytes[p] !== 10) s += String.fromCharCode(bytes[p++]); p++; return s; };
    const magic = line();
    if (!/^#\?(RADIANCE|RGBE)/.test(magic)) throw new Error("not a Radiance HDR");
    let l;
    while ((l = line()) !== "") { if (p >= bytes.length) throw new Error("HDR header not terminated"); }
    const dims = line().split(/\s+/);
    const h = +dims[1], w = +dims[3];
    if (!(w > 0 && h > 0) || dims[0] !== "-Y" || dims[2] !== "+X") throw new Error("unsupported HDR orientation");
    const out = new Float32Array(w * h * 3), scan = new Uint8Array(w * 4);
    for (let y = 0; y < h; y++) {
      if (w >= 8 && w < 32768 && bytes[p] === 2 && bytes[p + 1] === 2 && ((bytes[p + 2] << 8) | bytes[p + 3]) === w) {
        p += 4;
        for (let c = 0; c < 4; c++) {
          let x = 0;
          while (x < w) {
            let n = bytes[p++];
            if (n > 128) { n -= 128; const v = bytes[p++]; for (let k = 0; k < n; k++) scan[(x++) * 4 + c] = v; }
            else { for (let k = 0; k < n; k++) scan[(x++) * 4 + c] = bytes[p++]; }
          }
        }
      } else {
        for (let x = 0; x < w; x++) { for (let c = 0; c < 4; c++) scan[x * 4 + c] = bytes[p++]; }
      }
      for (let x = 0; x < w; x++) {
        const e = scan[x * 4 + 3], o = (y * w + x) * 3;
        if (!e) { out[o] = out[o + 1] = out[o + 2] = 0; continue; }
        const f = Math.pow(2, e - 136);
        out[o] = scan[x * 4] * f; out[o + 1] = scan[x * 4 + 1] * f; out[o + 2] = scan[x * 4 + 2] * f;
      }
    }
    return { w, h, data: out };
  }

  // Order-2 spherical-harmonic projection of an equirect map (irradiance, with
  // the clamped-cosine convolution folded into the coefficients).
  function shFromEquirect(env) {
    const sh = new Float32Array(27);
    const { w, h, data } = env;
    let wsum = 0;
    const step = Math.max(1, Math.floor(w / 256));
    for (let y = 0; y < h; y += step) {
      const th = (y + 0.5) / h * Math.PI, st = Math.sin(th), ct = Math.cos(th);
      for (let x = 0; x < w; x += step) {
        const ph = ((x + 0.5) / w - 0.5) * 2 * Math.PI;
        const d = [st * Math.sin(ph), ct, -st * Math.cos(ph)];
        const o = (y * w + x) * 3, wt = st;
        const b = [0.282095, 0.488603 * d[1], 0.488603 * d[2], 0.488603 * d[0],
          1.092548 * d[0] * d[1], 1.092548 * d[1] * d[2], 0.315392 * (3 * d[2] * d[2] - 1),
          1.092548 * d[0] * d[2], 0.546274 * (d[0] * d[0] - d[1] * d[1])];
        for (let k = 0; k < 9; k++) for (let c = 0; c < 3; c++) sh[k * 3 + c] += data[o + c] * b[k] * wt;
        wsum += wt;
      }
    }
    // irradiance / pi (outgoing radiance of a white Lambertian surface), with the
    // basis constants folded in so the shader evaluates bare polynomials
    const norm = 4 * Math.PI / wsum, band = [Math.PI, 2.094395, 2.094395, 2.094395, 0.785398, 0.785398, 0.785398, 0.785398, 0.785398];
    const basis = [0.282095, 0.488603, 0.488603, 0.488603, 1.092548, 1.092548, 0.315392, 1.092548, 0.546274];
    for (let k = 0; k < 9; k++) for (let c = 0; c < 3; c++) sh[k * 3 + c] *= norm * band[k] * basis[k] / Math.PI;
    return sh;
  }

  // ------------------------------------------------------------- shaders ---
  // Functions shared by several programs. Pure functions of their arguments:
  // every uniform is declared in the program that uses it.
  const GLSL_HASH = `
// GRIDFALL's own integer hash: two xorshift-multiply rounds with constants
// chosen for this engine (avalanche bias < 3 % in an exhaustive bit test).
uint gfMix(uint x) { x ^= x >> 16u; x *= 0x14018E5Bu; x ^= x >> 15u; x *= 0x28E332A5u; x ^= x >> 16u; return x; }
float gfHash(uvec3 v) { return float(gfMix(v.x ^ gfMix(v.y ^ gfMix(v.z))) >> 8u) * (1.0 / 16777216.0); }
float gfHash3(vec3 p) { return gfHash(floatBitsToUint(p)); }
`;

  // Lamp shadow atlas: LAMP_SLOTS rows of six cube faces, each a LAMP_TILE^2
  // depth tile rendered by a 90-degree perspective camera widened by a guard
  // band of LAMP_GUARD_PX texels, so filter taps near a face edge stay inside it.
  const LAMP_TILE = 256, LAMP_SLOTS = 4, LAMP_NEAR = 0.1, LAMP_GUARD = 1 + 4 / LAMP_TILE;
  // Overhead cover map: a top-down depth map of the opaque boxes, COVER_EXT
  // metres square, camera COVER_TOP metres up looking straight down.
  const COVER_RES = 512, COVER_EXT = 80, COVER_TOP = 60, COVER_NEAR = 0.5, COVER_FAR = 80;
  const glf = (x) => (Number.isInteger(x) ? x.toFixed(1) : String(x));

  // Lamp-atlas and cover-map lookups. No derivatives and no gl_FragCoord, so the
  // rain vertex shader can use them too (textureLod: vertex shaders have no
  // implicit LOD).
  const CHUNK_LAMP = `
// ---- lamp shadows: omnidirectional depth from the lamp atlas ---------------
// Face-local coordinates of D = P - lamp for the six cameras R.render draws
// (lookAt(lamp, lamp + axis, up); +/-X and +/-Z use up = +Y, +/-Y use up = +Z):
// xy across the face, z the depth along its axis (the perspective camera's
// view depth, which is what the tile stores).
vec3 lampFace(vec3 D, out float face) {
  vec3 A = abs(D);
  if (A.x >= A.y && A.x >= A.z) { face = D.x > 0.0 ? 0.0 : 1.0; return D.x > 0.0 ? vec3(D.z, D.y, A.x) : vec3(-D.z, D.y, A.x); }
  if (A.y >= A.z) { face = D.y > 0.0 ? 2.0 : 3.0; return D.y > 0.0 ? vec3(D.x, D.z, A.y) : vec3(-D.x, D.z, A.y); }
  face = D.z > 0.0 ? 4.0 : 5.0; return D.z > 0.0 ? vec3(-D.x, D.y, A.z) : vec3(D.x, D.y, A.z);
}
// linear view depth stored at uv of a tile (perspective depth un-projected)
float lampDepthAt(sampler2D atlas, float face, float slot, vec2 uv, float far) {
  vec2 t = (vec2(face, slot) + clamp(uv, 0.0, 1.0)) / vec2(6.0, ${glf(LAMP_SLOTS)});
  float z = textureLod(atlas, t, 0.0).r * 2.0 - 1.0;
  return 2.0 * far * ${glf(LAMP_NEAR)} / ((far + ${glf(LAMP_NEAR)}) - z * (far - ${glf(LAMP_NEAR)}));
}
// 1 lit, 0 shadowed. taps 4: a 2 x 2 rotated-grid filter for surfaces; 1 for
// points in the air (fog samples, rain drops). The bias grows with depth
// because a texel covers 2 z / LAMP_TILE metres there.
float lampShadow(sampler2D atlas, float slot, vec3 lp, float far, vec3 P, int taps) {
  float face;
  vec3 q = lampFace(P - lp, face);
  if (q.z >= far || q.z <= ${glf(LAMP_NEAR)}) return 1.0;
  vec2 uv = q.xy / (q.z * ${glf(LAMP_GUARD)}) * 0.5 + 0.5;
  float ref = q.z - (0.02 + 0.012 * q.z);
  if (taps < 4) return step(ref, lampDepthAt(atlas, face, slot, uv, far));
  const vec2 k[4] = vec2[4](vec2(-0.7, -0.3), vec2(0.3, -0.7), vec2(0.7, 0.3), vec2(-0.3, 0.7));
  float lit = 0.0;
  for (int i = 0; i < 4; i++) lit += step(ref, lampDepthAt(atlas, face, slot, uv + k[i] / ${glf(LAMP_TILE)}, far));
  return lit * 0.25;
}
// ---- overhead cover: 1 where an opaque box is above P (top-down depth map) --
float coverTap(sampler2D cm, mat4 vp, vec3 P, float bias) {
  vec4 c = vp * vec4(P, 1.0);
  vec3 q = c.xyz / c.w * 0.5 + 0.5;
  if (q.x <= 0.0 || q.x >= 1.0 || q.y <= 0.0 || q.y >= 1.0 || q.z >= 1.0) return 0.0;
  return step(textureLod(cm, q.xy, 0.0).r + bias, q.z);
}
// hard: is P itself under cover (rain, wetness, puddles); soft: the share of
// five taps 1 m apart that are, standing in for how much of the sky P sees.
// P is pushed 0.3 m off its surface first, so a wall face is not "under" its
// own top and the ground beside a wall is not under the wall.
vec2 coverAt(sampler2D cm, mat4 vp, vec3 P, vec3 Ng, float bias) {
  vec4 c = vp * vec4(P + Ng * 0.3, 1.0);
  vec3 q = c.xyz / c.w * 0.5 + 0.5;
  if (q.x <= 0.0 || q.x >= 1.0 || q.y <= 0.0 || q.y >= 1.0 || q.z >= 1.0) return vec2(0.0);
  // the map is a straight-down ortho view: 1 m along x or z is 1 / ${glf(COVER_EXT)} in uv
  const float du = 1.0 / ${glf(COVER_EXT)};
  float h = step(textureLod(cm, q.xy, 0.0).r + bias, q.z);
  float s = h * 2.0 + step(textureLod(cm, q.xy + vec2(du, 0.0), 0.0).r + bias, q.z)
          + step(textureLod(cm, q.xy - vec2(du, 0.0), 0.0).r + bias, q.z)
          + step(textureLod(cm, q.xy + vec2(0.0, du), 0.0).r + bias, q.z)
          + step(textureLod(cm, q.xy - vec2(0.0, du), 0.0).r + bias, q.z);
  return vec2(h, s / 6.0);
}
`;

  const CHUNK_PBR = `
const float PI = 3.14159265;
${GLSL_HASH}// GGX / Trowbridge-Reitz normal distribution, alpha = roughness^2. No epsilon
// in the denominator: d >= alpha^2 > 0 for n.h in [0, 1], and an epsilon there
// flattens the peak of a smooth lobe (it removed ~95 % of a puddle's highlight).
float dGgx(float noh, float a) {
  float a2 = a * a, c = min(noh, 1.0);
  float d = c * c * (a2 - 1.0) + 1.0;
  return a2 / (PI * d * d);
}
// height-correlated Smith visibility, G / (4 n.l n.v) (Heitz 2014)
float vSmith(float nov, float nol, float a) {
  float a2 = a * a;
  float gv = nol * sqrt(nov * nov * (1.0 - a2) + a2), gl = nov * sqrt(nol * nol * (1.0 - a2) + a2);
  return 0.5 / (gv + gl + 1e-5);
}
// (1 - x)^5 with the base clamped to [0, 1], by multiplication: pow() of a
// negative base is undefined in GLSL ES (NaN on D3D), and dot() of two unit
// vectors can exceed 1 by a rounding step
float oneMinus5(float x) { float k = clamp(1.0 - x, 0.0, 1.0), k2 = k * k; return k2 * k2 * k; }
vec3 fSchlick(vec3 f0, float voh) { return f0 + (1.0 - f0) * oneMinus5(voh); }
// Fresnel for the ambient lobe, damped by roughness (Lagarde 2011)
vec3 fSchlickRough(vec3 f0, float nov, float r) { return mix(f0, max(vec3(1.0 - r), f0), oneMinus5(nov)); }
// Geometric specular anti-aliasing (Kaplanyan et al. 2016; Tokuyoshi & Kaplanyan
// 2019): the spread of the shading normal across the pixel footprint (variance
// of a pixel-sized filter, 1/4 of the squared screen derivatives) is added to
// alpha^2, capped at 0.18. Without it an exact GGX peak on a bumped or rippled
// glossy surface aliases into sparkle. Takes and returns perceptual roughness.
float specAA(vec3 n, float rough) {
  vec3 dx = dFdx(n), dy = dFdy(n);
  float v = 0.25 * (dot(dx, dx) + dot(dy, dy));
  float a = rough * rough;
  return sqrt(sqrt(min(a * a + min(2.0 * v, 0.18), 1.0)));
}
// sRGB transfer functions (IEC 61966-2-1): authored colours are sRGB-encoded,
// the frame is sRGB-encoded at the end, glTF textures decode in hardware
vec3 srgbToLinear(vec3 c) {
  c = max(c, vec3(0.0));
  return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}
vec3 linearToSrgb(vec3 c) {
  c = max(c, vec3(0.0));
  return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}
vec2 equirectUv(vec3 d) { return vec2(atan(d.x, -d.z) / (2.0 * PI) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / PI); }
vec3 shIrradiance(vec3 n, vec3 s[9]) {
  return max(s[0] + s[1] * n.y + s[2] * n.z + s[3] * n.x + s[4] * (n.x * n.y) + s[5] * (n.y * n.z)
       + s[6] * (3.0 * n.z * n.z - 1.0) + s[7] * (n.x * n.z) + s[8] * (n.x * n.x - n.y * n.y), vec3(0.0));
}
// shadow: 16-tap rotated PCF on a NEAREST depth texture. The taps are this
// engine's own: best-candidate points in the unit disk drawn with gfMix
// (seed 0x6A11, 96 candidates per tap, minimum spacing 0.39).
float pcf(sampler2D sm, vec3 p, float texel, float bias) {
  if (p.x <= 0.0 || p.x >= 1.0 || p.y <= 0.0 || p.y >= 1.0 || p.z >= 1.0) return 1.0;
  const vec2 k[16] = vec2[16](vec2(-0.37,-0.41), vec2(0.37,0.91), vec2(0.92,-0.34), vec2(-0.74,0.50),
    vec2(0.33,-0.83), vec2(0.18,0.14), vec2(-0.95,-0.06), vec2(0.84,0.47), vec2(-0.31,0.91), vec2(-0.46,-0.87),
    vec2(0.30,-0.36), vec2(-0.31,0.29), vec2(0.63,-0.05), vec2(-0.81,-0.54), vec2(-0.03,-0.68), vec2(0.02,0.61));
  float r = gfHash(uvec3(uvec2(gl_FragCoord.xy), 0x51u)) * 6.2831, cr = cos(r), sr = sin(r), acc = 0.0;
  for (int i = 0; i < 16; i++) {
    vec2 o = vec2(k[i].x * cr - k[i].y * sr, k[i].x * sr + k[i].y * cr) * texel * 2.2;
    acc += (p.z - bias > texture(sm, p.xy + o).r) ? 0.0 : 1.0;
  }
  return acc / 16.0;
}
${CHUNK_LAMP}`;

  // lighting body shared by box / mesh fragment programs (string spliced at
  // "#pragma gf_lighting"); it reads only its function arguments.
  //   lpos[i] = (position, range)   lcol[i] = (candela-scaled colour, type: 1
  //   spot, 0 point, -1 point kept out of the fog)   ldir[i] = (spot axis, cone
  //   cosine)   lext[i] = (lamp-atlas slot or -1, source radius m, 0, 0)
  const CHUNK_LIGHT = `
vec3 lightAll(vec3 P, vec3 Ng, vec3 N, vec3 Vd, vec3 base, float rough, float metal, float ao, float shadow,
              vec3 sunDir, vec3 sunCol, vec4 lpos[16], vec4 lcol[16], vec4 ldir[16], vec4 lext[16], int lcount,
              sampler2D lampSh, vec3 sh[9], sampler2D envSpec, sampler2D brdfLut, float envMaxLod, float iblScale,
              vec3 iblTint, float skyCover) {
  float a = max(rough * rough, 0.0025);
  vec3 f0 = mix(vec3(0.04), base, metal), diffC = base * (1.0 - metal);
  float nov = clamp(dot(N, Vd), 1e-4, 1.0);
  vec2 ab = texture(brdfLut, vec2(nov, rough)).rg;
  // multiple-scattering compensation: a single-scatter GGX lobe returns only
  // E = A + B of the energy (35 % for a rough metal); the lost part comes back
  // scaled by F0 (Fdez-Aguera 2019, after Kulla & Conty 2017)
  vec3 eComp = 1.0 + f0 * (1.0 / max(ab.x + ab.y, 1e-3) - 1.0);
  vec3 col = vec3(0.0);
  // moon key. A source of angular radius r moves the half vector by r / 2, so
  // the lobe it reflects is about alpha + r / 2 wide (moon: r = 0.0045 rad)
  {
    vec3 L = normalize(-sunDir), H = normalize(L + Vd);
    float nol = max(dot(N, L), 0.0);
    if (nol > 0.0 && shadow > 0.0) {
      float aL = a + 0.00225;
      vec3 F = fSchlick(f0, max(dot(Vd, H), 0.0));
      vec3 spec = dGgx(max(dot(N, H), 0.0), aL) * vSmith(nov, nol, aL) * F * eComp;
      col += ((1.0 - F) * diffC / PI + spec) * sunCol * nol * shadow;
    }
  }
  for (int i = 0; i < 16; i++) {
    if (i >= lcount) break;
    vec3 Lv = lpos[i].xyz - P; float d2 = dot(Lv, Lv), d = sqrt(d2);
    vec3 L = Lv / max(d, 1e-4);
    float range = lpos[i].w;
    float win = clamp(1.0 - pow(d / range, 4.0), 0.0, 1.0); win *= win;
    float att = win / (d2 + 0.25);
    if (lcol[i].w > 0.5) {                     // spot
      float cd = dot(-L, ldir[i].xyz);
      att *= smoothstep(ldir[i].w, mix(ldir[i].w, 1.0, 0.35), cd);
    }
    float nol = max(dot(N, L), 0.0);
    if (nol <= 0.0 || att <= 0.0) continue;
    // occlusion from the lamp atlas, sampled a little off the surface (normal
    // offset of ~1.5 texels at this distance) so the surface does not shadow itself
    if (lext[i].x >= 0.0) {
      att *= lampShadow(lampSh, lext[i].x, lpos[i].xyz, range, P + Ng * (0.02 + 0.012 * d), 4);
      if (att <= 0.0) continue;
    }
    float aL = min(a + 0.5 * lext[i].y / max(d, 0.05), 1.0);   // the lamp's own size widens its highlight
    vec3 H = normalize(L + Vd);
    vec3 F = fSchlick(f0, max(dot(Vd, H), 0.0));
    vec3 spec = dGgx(max(dot(N, H), 0.0), aL) * vSmith(nov, nol, aL) * F * eComp;
    // contact darkening: the screen-space AO also takes 60 % off the lamps'
    // diffuse (their shadow maps are too coarse for feet, corners and kerbs)
    col += ((1.0 - F) * diffC / PI * mix(1.0, ao, 0.6) + spec) * lcol[i].rgb * nol * att;
  }
  // image-based ambient: the sky (and the bounce light this renderer has no GI
  // for). Under cover the sky is mostly hidden: diffuse loses up to 75 %, and
  // reflections lose it in proportion to how far up they look
  vec3 Fa = fSchlickRough(f0, nov, rough);
  vec3 kd = (1.0 - Fa) * (1.0 - metal);
  vec3 R = reflect(-Vd, N);
  float skyD = 1.0 - 0.75 * skyCover, skyS = 1.0 - 0.75 * skyCover * smoothstep(0.0, 0.7, R.y);
  vec3 irr = shIrradiance(N, sh) * iblTint * (iblScale * skyD);
  vec3 pre = textureLod(envSpec, equirectUv(R), rough * envMaxLod).rgb * iblTint * (iblScale * skyS);
  // specular occlusion is derived from the AO (Lagarde & de Rousiers 2014), so
  // the reflection takes it instead of the AO, not on top of it
  float specOcc = clamp(pow(nov + ao, exp2(-16.0 * rough - 1.0)) - 1.0 + ao, 0.0, 1.0);
  col += kd * irr * base * ao + pre * (Fa * ab.x + ab.y) * eComp * specOcc;
  return col;
}
// Lamp light scattered toward the eye by mist and rain droplets along the view
// ray [0, tmax], single scattering with a Henyey-Greenstein phase function
// (droplets scatter forwards, g ~ 0.5). With tc the ray parameter nearest the
// lamp and d the distance there, substituting theta = atan((t - tc) / d) turns
// dt / r^2 into dtheta / d (the analytic point-light solution, Sun et al. 2005,
// atan form as in Macklin 2010; see docs/THIRD_PARTY.md), so midpoint samples
// uniform in theta importance-sample the 1/r^2 falloff exactly; the phase
// function and, for lamps in the atlas, their visibility are taken at those
// samples, so a lamp behind a wall lights no air on this side of it.
// Spots (the visor lamp) and flash lights are left out, as the fog was before.
vec3 inScatter(vec3 ro, vec3 rd, float tmax, vec4 lpos[16], vec4 lcol[16], vec4 lext[16], int lcount,
               sampler2D lampSh, float sigma, float g) {
  vec3 acc = vec3(0.0);
  if (sigma <= 0.0) return acc;
  float g2 = g * g, pn = (1.0 - g2) / (4.0 * PI);
  for (int i = 0; i < 6; i++) {
    if (i >= lcount) break;
    if (lcol[i].w != 0.0) continue;
    vec3 toL = lpos[i].xyz - ro;
    float tc = dot(toL, rd);
    float d = sqrt(max(dot(toL, toL) - tc * tc, 0.0) + 0.09);   // 0.3 m source radius: no singularity
    if (d > lpos[i].w) continue;            // the ray never comes within the lamp's range: ~1/d, negligible
    float th0 = atan(-tc / d), dth = (atan((tmax - tc) / d) - th0) * 0.25, s = 0.0;
    for (int k = 0; k < 4; k++) {
      float th = th0 + (float(k) + 0.5) * dth;
      // cos(scattering angle) = -sin(theta): light that passes the eye-side of
      // the lamp and carries on toward the eye is scattered forwards
      float ph = pn / pow(1.0 + g2 + 2.0 * g * sin(th), 1.5);
      if (lext[i].x >= 0.0) ph *= lampShadow(lampSh, lext[i].x, lpos[i].xyz, lpos[i].w, ro + rd * (tc + d * tan(th)), 1);
      s += ph;
    }
    acc += lcol[i].rgb * (s * dth / d);
  }
  return acc * sigma;
}
`;

  const VS_BOX = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUV;
layout(location=3) in vec4 iA;
layout(location=4) in vec4 iB;
layout(location=5) in vec4 iC;
layout(location=6) in vec4 iD;
layout(location=7) in vec4 iE;
uniform mat4 uView, uProj, uToWorld;
invariant gl_Position;
// per-instance values are flat: an interpolated 512.0 lands on 511.9999 on
// some pixels and the monitor test failed on random pixels (white noise)
out vec3 vWorld; out vec3 vNormal; out vec3 vHalf; out vec4 vCol; flat out vec4 vMat; flat out vec4 vFlags;
flat out float vMatId; out vec2 vUV;
void main() {
  float yaw = iA.w, cy = cos(yaw), sy = sin(yaw);
  vec3 local = aPos * iB.xyz;
  vec3 p = vec3(local.x * cy + local.z * sy, local.y, -local.x * sy + local.z * cy) + iA.xyz;
  vec3 n = vec3(aNormal.x * cy + aNormal.z * sy, aNormal.y, -aNormal.x * sy + aNormal.z * cy);
  vec4 w = uToWorld * vec4(p, 1.0);
  vWorld = w.xyz; vNormal = normalize(mat3(uToWorld) * n);
  vHalf = iB.xyz; vCol = iC; vMat = iD; vFlags = iE; vMatId = iB.w; vUV = aUV * iD.w;
  gl_Position = uProj * uView * vec4(p, 1.0);
}`;

  const FS_BOX = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec3 vWorld; in vec3 vNormal; in vec3 vHalf; in vec4 vCol; flat in vec4 vMat; flat in vec4 vFlags;
flat in float vMatId; in vec2 vUV;
uniform vec3 uEye, uSunDir, uSunCol, uFogCol, uIblTint;
uniform vec3 uSH[9];
uniform vec4 uLightPos[16], uLightCol[16], uLightDir[16], uLightExt[16];
uniform int uLightCount;
uniform mat4 uShadowVP, uCoverVP, uToWorld;
uniform sampler2D uShadow, uEnvSpec, uBrdf, uAO, uScreen, uDetailTex, uLampShadow, uCover;
uniform vec2 uViewport;
uniform float uTime, uWet, uEnvMaxLod, uIblScale, uFogDensity, uShadowTexel, uShadowBias, uUseAO, uUseShadow, uDetail, uUnlit,
              uUseCover, uCoverBias, uScatterG, uEmissiveGain;
out vec4 oColor;
#pragma gf_pbr
#pragma gf_lighting
// procedural surface: albedo, roughness, normal perturbation, porosity
// Surface detail comes from a baked, tileable, mip-mapped atlas (see FS_BAKE):
//   r = fbm (8 cells / tile), g = grain (64 / tile), b = cellular distance (32 /
//   tile), a = vertical streaks. Mip-mapping filters detail that is finer than a
//   pixel, and six texture reads replace ~100 hash evaluations per fragment.
vec4 dtl(vec2 uv) { return texture(uDetailTex, uv); }
void surface(float mat, vec3 P, vec3 N, vec3 base, float roughIn, out vec3 alb, out float rough, out vec3 nOut, out float porous) {
  alb = base; rough = roughIn; nOut = N; porous = 0.0;
  if (uDetail < 0.5) return;
  vec3 an = abs(N);
  vec2 uv = an.y > 0.5 ? P.xz : (an.x > an.z ? P.zy : P.xy);
  float m = floor(mat + 0.5);
  float h = 0.0;
  bool street = an.y > 0.5 && N.y > 0.0 && P.y < 0.2 && (m > 3.5 || (m > 1.5 && m < 2.5));
  if (m < 0.5) {                                        // glass and generic effects: authored roughness
    porous = 0.0;
  } else if (m < 1.5) {                                 // plaster / drywall, grime and rain streaks
    float g = dtl(uv * 0.25).r, streak = dtl(uv * vec2(0.20, 0.30)).a;
    alb = base * (0.80 + 0.30 * g) * mix(1.0, 0.72, smoothstep(0.55, 0.8, streak));
    h = g * 0.4 + dtl(uv * 0.7).g * 0.15; rough = 0.88; porous = 0.8;
  } else if (street) {                                  // asphalt street (the ground slab)
    float agg = dtl(uv * 1.2).b;
    float g = dtl(uv * 0.16).r;
    float crack = 1.0 - smoothstep(0.0, 0.05, abs(dtl(uv * 0.07 + 0.31).b - 0.55));
    alb = vec3(0.075, 0.074, 0.072) * (0.75 + 0.5 * g) + vec3(0.06) * smoothstep(0.30, 0.10, agg);
    alb *= 1.0 - 0.55 * crack;
    h = (0.3 - agg) * 0.6 - crack * 0.8 + g * 0.3; rough = 0.82; porous = 1.0;
  } else if (m < 2.5) {
    if (an.y < 0.5 && vHalf.y > 1.2 && max(vHalf.x, vHalf.z) > 1.2) {   // building wall: brick courses
      vec2 b = vec2(uv.x / 0.215, uv.y / 0.075);
      b.x += 0.5 * mod(floor(b.y), 2.0);                        // running bond: odd courses shift half a brick
      vec2 f = fract(b);
      float edge = min(min(f.x, 1.0 - f.x) * 0.215, min(f.y, 1.0 - f.y) * 0.075);
      float fw = max(length(dFdx(P)), length(dFdy(P)));          // mortar lines fade before they alias
      float mortar = mix(1.0 - smoothstep(0.004, 0.009, edge), 0.22, smoothstep(0.004, 0.012, fw));
      vec2 id = floor(b);
      float tone = gfHash3(vec3(id, 3.3));
      vec4 d = dtl(uv * 0.33);
      vec3 brick = base * vec3(1.15, 0.78, 0.66) * (0.70 + 0.45 * tone) * (0.85 + 0.25 * dtl(uv * 1.6).g);
      alb = mix(brick, vec3(0.30, 0.29, 0.27) * 0.9, mortar);
      float streak = dtl(uv * vec2(0.25, 0.22)).a;
      alb *= mix(1.0, 0.70, smoothstep(0.55, 0.85, streak)) * mix(0.62, 1.0, smoothstep(0.0, 0.9, P.y)) * (0.85 + 0.3 * d.r);
      h = (1.0 - mortar) * 0.6 + dtl(uv * 2.2).g * 0.25; rough = mix(0.86, 0.95, mortar); porous = 0.9;
    } else {                                           // cast concrete
      float g = dtl(uv * 0.3).r, pits = smoothstep(0.12, 0.04, dtl(uv * 0.8).b);
      alb = base * (0.78 + 0.34 * g) * (1.0 - 0.25 * pits);
      alb *= mix(0.7, 1.0, smoothstep(0.0, 0.6, P.y));
      h = g * 0.5 - pits * 0.5 + dtl(uv).g * 0.12; rough = 0.9; porous = 0.75;
    }
  } else if (m < 3.5) {                                 // steel: brushed, painted, chipped
    float br = dtl(vec2(uv.x * 2.0, uv.y * 0.05)).a;
    float chip = smoothstep(0.62, 0.66, dtl(uv * 0.5).r);
    alb = mix(base * (0.92 + 0.12 * br), vec3(0.42, 0.40, 0.38) * (0.8 + 0.3 * br), chip);
    rough = mix(clamp(roughIn, 0.25, 0.7), 0.32, chip) + br * 0.08;
    h = br * 0.15 - chip * 0.2; porous = 0.15;
  } else {                                             // bedrock
    float g = dtl(uv * 0.2).r;
    alb = base * (0.7 + 0.5 * g); h = g; rough = 0.92; porous = 0.7;
  }
  // bump from the height field (screen-space derivatives, no tangents needed)
  vec3 dpx = dFdx(P), dpy = dFdy(P);
  float hx = dFdx(h), hy = dFdy(h);
  vec3 r1 = cross(dpy, N), r2 = cross(N, dpx);
  float det = dot(dpx, r1);
  vec3 grad = (hx * r1 + hy * r2) / (abs(det) > 1e-9 ? det : 1e-9);
  nOut = normalize(N - grad * 0.012);
}
void main() {
  vec3 N = normalize(vNormal);
  if (!gl_FrontFacing) N = -N;                         // inner faces of a translucent volume
  vec3 base = srgbToLinear(vCol.rgb);                  // authored colours are sRGB-encoded
  float alpha = clamp(vCol.a, 0.0, 1.0);               // < 1: drawn in the blended pass, premultiplied
  float rough = clamp(vMat.y, 0.04, 1.0), metal = clamp(vMat.z, 0.0, 1.0);
  float emissive = clamp(vMat.x, 0.0, 4.0);
  if (vFlags.x >= 512.0) {                             // render-to-texture monitor: a self-lit panel
    // flag bit 10 (1024): a planar mirror whose texture is the reflected view
    // through this camera, so it is sampled at the pixel's screen position
    vec2 suv = vFlags.x >= 1024.0 ? gl_FragCoord.xy / uViewport : vUV / 3.0;
    vec3 scr = srgbToLinear(texture(uScreen, suv).rgb);
    float scan = vFlags.x >= 1024.0 ? 1.0 : 0.94 + 0.06 * sin(vUV.y * 210.0 + uTime * 6.0);   // glass has no scan lines
    oColor = vec4(scr * scan * 1.6, 1.0);
    return;
  }
  // the emissive law: emitted radiance is linear in the authored emissive, with
  // no offset (glTF: emissiveFactor x texture), so 0 emits nothing and small
  // values emit little; the gain (~6x albedo on screen) lets a FLAG.light box
  // at 1.0 read as a lamp
  vec3 em = base * (emissive * uEmissiveGain);
  if (uUnlit > 0.5) { vec3 col = base + em; oColor = vec4(col * alpha, alpha); return; }
  vec3 alb; float porous; vec3 Nd;
  // procedural detail in the instance's own space: the world for level boxes
  // (uToWorld = identity), view space for the viewmodel, so the pattern sticks
  // to the guns instead of sliding over them as the player walks. uToWorld is
  // rigid (identity or the inverse view), so its inverse rotation is R^T
  mat3 Rw = mat3(uToWorld), Rt = transpose(Rw);
  surface(vMatId, Rt * (vWorld - uToWorld[3].xyz), Rt * N, base, rough, alb, rough, Nd, porous);
  Nd = normalize(Rw * Nd);
  // overhead cover: no rain, wetness or puddles under a roof, and less sky
  vec2 cov = uUseCover > 0.5 ? coverAt(uCover, uCoverVP, vWorld, N, uCoverBias) : vec2(0.0);
  float wl = uWet * (1.0 - cov.x);
  // rain: porous surfaces darken, everything gets a water film; puddles on up-facing ground
  float wet = wl * porous;
  alb *= mix(1.0, 0.55, wet);
  rough = mix(rough, 0.18, wl * (0.35 + 0.5 * porous));
  if (N.y > 0.7 && vWorld.y < 0.25 && wl > 0.0) {
    float pud = smoothstep(0.50, 0.60, dtl(vWorld.xz * 0.045 + 0.13).r);
    vec2 cell = floor(vWorld.xz * 2.2), f = fract(vWorld.xz * 2.2) - 0.5;
    float seed = gfHash3(vec3(cell, 7.0)), t = fract(uTime * 0.9 + seed);
    float ring = sin((length(f) - t * 0.5) * 60.0) * exp(-t * 4.0) * smoothstep(0.5, 0.2, length(f));
    Nd = normalize(mix(Nd, vec3(0.0, 1.0, 0.0), pud * wl) + vec3(f.x, 0.0, f.y) * ring * 0.25 * pud * wl);
    rough = mix(rough, 0.03, pud * wl);
    alb *= mix(1.0, 0.6, pud * wl);
    metal *= 1.0 - pud;
  }
  rough = specAA(Nd, rough);
  vec3 Vd = normalize(uEye - vWorld);
  vec4 lp = uShadowVP * vec4(vWorld + N * 0.05, 1.0);
  float shadow = uUseShadow > 0.5 ? pcf(uShadow, lp.xyz / lp.w * 0.5 + 0.5, uShadowTexel, uShadowBias) : 1.0;
  // the AO buffer holds the opaque surface behind a translucent one: not its own
  float ao = uUseAO > 0.5 && alpha > 0.999 ? texture(uAO, gl_FragCoord.xy / uViewport).r : 1.0;
  vec3 col = lightAll(vWorld, N, Nd, Vd, alb, rough, metal, ao, shadow, uSunDir, uSunCol,
                      uLightPos, uLightCol, uLightDir, uLightExt, uLightCount, uLampShadow,
                      uSH, uEnvSpec, uBrdf, uEnvMaxLod, uIblScale, uIblTint, cov.y);
  col += em;
  // fog: extinction toward the airlight, plus lamp light scattered into the ray
  float dist = length(uEye - vWorld);
  col = mix(col, uFogCol, 1.0 - exp(-uFogDensity * dist))
      + inScatter(uEye, -Vd, dist, uLightPos, uLightCol, uLightExt, uLightCount, uLampShadow, uFogDensity, uScatterG);
  col = min(col, vec3(60000.0));                       // a GGX peak must not overflow RGBA16F to +Inf
  oColor = vec4(col * alpha, alpha);
}`;

  const VS_MESH = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec2 aUV;
layout(location=3) in vec4 aTangent;
layout(location=4) in uvec4 aJoints;
layout(location=5) in vec4 aWeights;
uniform mat4 uView, uProj, uModel;
uniform sampler2D uBones;
uniform int uBoneRow, uSkinned;
invariant gl_Position;
out vec3 vWorld; out vec3 vNormal; out vec4 vTangent; out vec2 vUV;
mat4 bone(uint j) {
  int x = int(j) * 4;
  return mat4(texelFetch(uBones, ivec2(x, uBoneRow), 0), texelFetch(uBones, ivec2(x + 1, uBoneRow), 0),
              texelFetch(uBones, ivec2(x + 2, uBoneRow), 0), texelFetch(uBones, ivec2(x + 3, uBoneRow), 0));
}
void main() {
  mat4 skin = mat4(1.0);
  if (uSkinned > 0) {
    skin = bone(aJoints.x) * aWeights.x + bone(aJoints.y) * aWeights.y + bone(aJoints.z) * aWeights.z + bone(aJoints.w) * aWeights.w;
  }
  mat4 m = uModel * skin;
  vec4 w = m * vec4(aPos, 1.0);
  vWorld = w.xyz;
  vNormal = normalize(mat3(m) * aNormal);
  vTangent = vec4(normalize(mat3(m) * aTangent.xyz), aTangent.w);
  vUV = aUV;
  gl_Position = uProj * uView * w;
}`;

  const FS_MESH = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec3 vWorld; in vec3 vNormal; in vec4 vTangent; in vec2 vUV;
uniform vec3 uEye, uSunDir, uSunCol, uFogCol, uIblTint, uTint, uEmissive;
uniform vec3 uSH[9];
uniform vec4 uLightPos[16], uLightCol[16], uLightDir[16], uLightExt[16];
uniform int uLightCount, uHasTangent;
uniform mat4 uShadowVP, uCoverVP;
uniform sampler2D uShadow, uEnvSpec, uBrdf, uAO, uBaseTex, uNormalTex, uMrTex, uEmTex, uLampShadow, uCover;
uniform vec2 uViewport;
uniform float uWet, uEnvMaxLod, uIblScale, uFogDensity, uShadowTexel, uShadowBias, uUseAO, uUseShadow, uUseNormal, uAlphaCut,
              uRoughF, uMetalF, uHit, uUseCover, uCoverBias, uScatterG;
out vec4 oColor;
#pragma gf_pbr
#pragma gf_lighting
void main() {
  vec4 bc = texture(uBaseTex, vUV);
  if (bc.a < uAlphaCut) discard;
  vec3 base = bc.rgb * uTint;
  vec3 mr = texture(uMrTex, vUV).rgb;
  float rough = clamp(mr.g * uRoughF, 0.04, 1.0), metal = clamp(mr.b * uMetalF, 0.0, 1.0);
  vec3 N = normalize(vNormal);
  if (!gl_FrontFacing) N = -N;
  vec3 Ng = N;
  if (uUseNormal > 0.5) {
    vec3 t = texture(uNormalTex, vUV).xyz * 2.0 - 1.0;
    vec3 T, B;
    if (uHasTangent > 0) { T = normalize(vTangent.xyz - N * dot(N, vTangent.xyz)); B = cross(N, T) * vTangent.w; }
    else {
      // no tangents in the mesh: the two screen steps give dP = T du + B dv
      // twice; invert that 2x2 system (Lengyel's UV-gradient method on screen
      // derivatives, as Schueler 2013 does), then make T orthogonal to N
      vec3 ex = dFdx(vWorld), ey = dFdy(vWorld); vec2 sx = dFdx(vUV), sy = dFdy(vUV);
      float jd = sx.x * sy.y - sy.x * sx.y;
      float ji = abs(jd) > 1e-14 ? 1.0 / jd : 0.0;
      vec3 tu = (ex * sy.y - ey * sx.y) * ji, tv = (ey * sx.x - ex * sy.x) * ji;
      vec3 to = tu - N * dot(N, tu);
      T = dot(to, to) > 1e-20 ? normalize(to) : normalize(cross(abs(N.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), N));
      B = cross(N, T);
      if (dot(B, tv) < 0.0) B = -B;
      B = -B;                                        // glTF texture v runs downwards
    }
    N = normalize(T * t.x + B * t.y + N * max(t.z, 0.05));
  }
  vec2 cov = uUseCover > 0.5 ? coverAt(uCover, uCoverVP, vWorld, Ng, uCoverBias) : vec2(0.0);
  float wl = uWet * (1.0 - cov.x);                    // dry under a roof
  base *= mix(1.0, 0.78, wl * 0.6);
  rough = specAA(N, mix(rough, rough * 0.55, wl));
  vec3 Vd = normalize(uEye - vWorld);
  vec4 lp = uShadowVP * vec4(vWorld + Ng * 0.04, 1.0);
  float shadow = uUseShadow > 0.5 ? pcf(uShadow, lp.xyz / lp.w * 0.5 + 0.5, uShadowTexel, uShadowBias) : 1.0;
  float ao = uUseAO > 0.5 ? texture(uAO, gl_FragCoord.xy / uViewport).r : 1.0;
  vec3 col = lightAll(vWorld, Ng, N, Vd, base, rough, metal, ao, shadow, uSunDir, uSunCol,
                      uLightPos, uLightCol, uLightDir, uLightExt, uLightCount, uLampShadow,
                      uSH, uEnvSpec, uBrdf, uEnvMaxLod, uIblScale, uIblTint, cov.y);
  col += uEmissive * texture(uEmTex, vUV).rgb + vec3(1.0, 0.95, 0.9) * uHit * 0.6;
  // the same fog and lamp in-scatter as the boxes, so bodies do not cut dark
  // holes in the glowing air around a lamp
  float dist = length(uEye - vWorld);
  col = mix(col, uFogCol, 1.0 - exp(-uFogDensity * dist))
      + inScatter(uEye, -Vd, dist, uLightPos, uLightCol, uLightExt, uLightCount, uLampShadow, uFogDensity, uScatterG);
  oColor = vec4(min(col, vec3(60000.0)), 1.0);
}`;

  // depth-only programs (shadow map + pre-pass), boxes and meshes
  const VS_BOX_DEPTH = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
layout(location=0) in vec3 aPos;
layout(location=3) in vec4 iA;
layout(location=4) in vec4 iB;
layout(location=6) in vec4 iD;
uniform mat4 uView, uProj;
uniform float uCullEmit, uMinSize;
invariant gl_Position;
void main() {
  float yaw = iA.w, cy = cos(yaw), sy = sin(yaw);
  vec3 local = aPos * iB.xyz;
  vec3 p = vec3(local.x * cy + local.z * sy, local.y, -local.x * sy + local.z * cy) + iA.xyz;
  gl_Position = uProj * uView * vec4(p, 1.0);
  // emitters cast no shadow (a lamp's own fixture would black it out); the
  // cover map also skips boxes smaller than uMinSize (guns, debris)
  if ((uCullEmit > 0.5 && iD.x > 0.0) || max(iB.x, max(iB.y, iB.z)) < uMinSize) gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
}`;
  const VS_MESH_DEPTH = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
layout(location=0) in vec3 aPos;
layout(location=2) in vec2 aUV;
layout(location=4) in uvec4 aJoints;
layout(location=5) in vec4 aWeights;
uniform mat4 uView, uProj, uModel;
uniform sampler2D uBones;
uniform int uBoneRow, uSkinned;
invariant gl_Position;
out vec2 vUV;
mat4 bone(uint j) {
  int x = int(j) * 4;
  return mat4(texelFetch(uBones, ivec2(x, uBoneRow), 0), texelFetch(uBones, ivec2(x + 1, uBoneRow), 0),
              texelFetch(uBones, ivec2(x + 2, uBoneRow), 0), texelFetch(uBones, ivec2(x + 3, uBoneRow), 0));
}
void main() {
  mat4 skin = mat4(1.0);
  if (uSkinned > 0) {
    skin = bone(aJoints.x) * aWeights.x + bone(aJoints.y) * aWeights.y + bone(aJoints.z) * aWeights.z + bone(aJoints.w) * aWeights.w;
  }
  mat4 m = uModel * skin;
  vec4 w = m * vec4(aPos, 1.0);
  vUV = aUV;
  gl_Position = uProj * uView * w;
}`;
  const FS_DEPTH = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
out vec4 oColor;
void main() { oColor = vec4(1.0); }`;
  // glTF alphaMode MASK in the depth passes: a cut-out texel must not write
  // pre-pass depth (the main pass would show sky through it) or cast a shadow
  const FS_MESH_DEPTH = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUV;
uniform sampler2D uBaseTex;
uniform float uAlphaCut;
out vec4 oColor;
void main() {
  if (uAlphaCut > 0.0 && texture(uBaseTex, vUV).a < uAlphaCut) discard;
  oColor = vec4(1.0);
}`;

  // fullscreen triangle
  const VS_FS = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
out vec2 vUv;
// one triangle whose corners (0,0), (2,0), (0,2) in uv cover the unit square
const vec2 CORNER[3] = vec2[3](vec2(0.0, 0.0), vec2(2.0, 0.0), vec2(0.0, 2.0));
void main() {
  vUv = CORNER[gl_VertexID];
  gl_Position = vec4(vUv * 2.0 - 1.0, 0.0, 1.0);
}`;

  const FS_SSAO = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uDepth;
uniform mat4 uInvProj, uProj;
uniform float uRadius, uTime;
out vec4 oColor;
vec3 viewPos(vec2 uv) {
  float d = texture(uDepth, uv).r * 2.0 - 1.0;
  vec4 p = uInvProj * vec4(uv * 2.0 - 1.0, d, 1.0);
  return p.xyz / p.w;
}
${GLSL_HASH}void main() {
  float raw = texture(uDepth, vUv).r;
  vec3 P = viewPos(vUv);
  vec3 dx = dFdx(P), dy = dFdy(P);              // derivatives in uniform control flow
  if (raw >= 1.0) { oColor = vec4(1.0); return; }
  vec3 cr = cross(dx, dy);
  vec3 N = dot(cr, cr) > 1e-12 ? normalize(cr) : vec3(0.0, 0.0, 1.0);
  float ang = gfHash(uvec3(uvec2(gl_FragCoord.xy), 0xA0u)) * 6.2831;
  vec3 rv = vec3(cos(ang), sin(ang), 0.0);
  vec3 T = normalize(rv - N * dot(rv, N)), B = cross(N, T);
  float occ = 0.0;
  // 12 directions on a golden-angle spiral over the normal-oriented hemisphere,
  // reaching further out as they flatten. A sample counts as occluded when the
  // visible surface at its screen position lies in front of it; occluders more
  // than one radius in front of P fade out, so a far wall casts no halo.
  for (int i = 0; i < 12; i++) {
    float fi = float(i);
    float r = (fi + 0.5) / 12.0;
    float a = fi * 2.39996;
    vec3 k = vec3(cos(a) * sqrt(1.0 - r), sin(a) * sqrt(1.0 - r), sqrt(r));
    vec3 S = P + (T * k.x + B * k.y + N * k.z) * uRadius * (0.15 + 0.85 * r * sqrt(r));
    vec4 c = uProj * vec4(S, 1.0);
    vec2 suv = c.xy / c.w * 0.5 + 0.5;
    if (suv.x < 0.0 || suv.y < 0.0 || suv.x > 1.0 || suv.y > 1.0) continue;
    float sz = viewPos(suv).z;
    float inFront = step(0.02, sz - S.z);                       // view space looks down -z
    float fade = 1.0 - smoothstep(uRadius, 2.0 * uRadius, abs(sz - P.z));
    occ += inFront * fade;
  }
  oColor = vec4(vec3(clamp(1.0 - occ / 12.0 * 1.15, 0.0, 1.0)), 1.0);
}`;

  const FS_BLUR_AO = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uSrc, uDepth;
uniform vec2 uTexel;
out vec4 oColor;
void main() {
  float d0 = texture(uDepth, vUv).r, s = 0.0, w = 0.0;
  for (int y = -2; y <= 2; y++) for (int x = -2; x <= 2; x++) {
    vec2 o = vec2(float(x), float(y)) * uTexel;
    float d = texture(uDepth, vUv + o).r;
    float k = 1.0 / (1.0 + abs(d - d0) * 4000.0);
    s += texture(uSrc, vUv + o).r * k; w += k;
  }
  oColor = vec4(vec3(s / max(w, 1e-4)), 1.0);
}`;

  const FS_PREFILTER = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uSrc;
uniform float uRough, uSrcLod;
out vec4 oColor;
const float PI = 3.14159265;
vec2 equirectUv(vec3 d) { return vec2(atan(d.x, -d.z) / (2.0 * PI) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / PI); }
// 2D low-discrepancy set: a Fibonacci lattice (i / n, fract(i / golden ratio))
vec2 lds(int i, int n) { return vec2((float(i) + 0.5) / float(n), fract(float(i) * 0.6180339887)); }
void main() {
  float th = vUv.y * PI, ph = (vUv.x - 0.5) * 2.0 * PI;
  vec3 N = vec3(sin(th) * sin(ph), cos(th), -sin(th) * cos(ph));
  // roughness 0: a straight copy, read at the source mip whose texels match this
  // level's (LOD 0 of a wider map into a narrower target would alias)
  if (uRough < 0.01) { oColor = vec4(textureLod(uSrc, vUv, uSrcLod).rgb, 1.0); return; }
  vec3 up = abs(N.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
  vec3 T = normalize(cross(up, N)), B = cross(N, T);
  float a = uRough * uRough;
  vec3 acc = vec3(0.0); float wsum = 0.0;
  // GGX-distributed half vectors around N (the view is taken along N), each
  // reflected into a light direction; weighted by n.l
  for (int i = 0; i < 64; i++) {
    vec2 u = lds(i, 64);
    float c2 = (1.0 - u.y) / (1.0 + (a * a - 1.0) * u.y);   // cos^2 of the half vector's polar angle
    float ch = sqrt(c2), sh = sqrt(max(1.0 - c2, 0.0)), az = 2.0 * PI * u.x;
    vec3 h = T * (sh * cos(az)) + B * (sh * sin(az)) + N * ch;
    vec3 l = 2.0 * ch * h - N;                              // dot(N, h) == ch
    float w = dot(N, l);
    if (w > 0.0) { acc += textureLod(uSrc, equirectUv(l), uSrcLod).rgb * w; wsum += w; }
  }
  oColor = vec4(acc / max(wsum, 1e-4), 1.0);
}`;

  // tileable detail atlas, baked once at start-up (periodic value noise / cells)
  const FS_BAKE = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
out vec4 oColor;
${GLSL_HASH}float h2(vec2 p, vec2 per) { p = mod(p, per); return gfHash(uvec3(uvec2(ivec2(p + 0.5)), 0xB4u)); }
// periodic lattice value noise (Perlin 1985): hashed corner values, eased
// bilinear blend
float pnoise(vec2 p, vec2 per) {
  vec2 cell = floor(p), t = smoothstep(0.0, 1.0, fract(p));
  float n00 = h2(cell, per), n10 = h2(cell + vec2(1.0, 0.0), per);
  float n01 = h2(cell + vec2(0.0, 1.0), per), n11 = h2(cell + vec2(1.0, 1.0), per);
  float lo = n00 + (n10 - n00) * t.x, hi = n01 + (n11 - n01) * t.x;
  return lo + (hi - lo) * t.y;
}
float pfbm(vec2 p, vec2 per, int oct) {
  float s = 0.0, a = 0.5, n = 0.0;
  for (int i = 0; i < 6; i++) { if (i >= oct) break; s += a * pnoise(p, per); n += a; p *= 2.0; per *= 2.0; a *= 0.5; }
  return s / n;
}
// F1 cellular noise (Worley 1996): distance to the nearest jittered feature
// point among the 3 x 3 cells around p. The point in p's own cell is never
// farther than sqrt(2), so 2.0 is a safe start
float pcells(vec2 p, vec2 per) {
  vec2 cell = floor(p), local = p - cell;
  float best = 2.0;
  for (int k = 0; k < 9; k++) {
    vec2 off = vec2(float(k % 3 - 1), float(k / 3 - 1)), id = cell + off;
    vec2 feature = off + vec2(h2(id, per), h2(id + vec2(17.0, 31.0), per));
    best = min(best, distance(feature, local));
  }
  return best;
}
void main() {
  vec2 p = vUv;
  float r = pfbm(p * 8.0, vec2(8.0), 5);
  float g = pfbm(p * 64.0, vec2(64.0), 3);
  float b = pcells(p * 32.0, vec2(32.0));
  float a = pfbm(vec2(p.x * 48.0, p.y * 3.0), vec2(48.0, 3.0), 4);
  oColor = vec4(r, g, clamp(b, 0.0, 1.0), a);
}`;

  const FS_BRDF = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
out vec4 oColor;
const float PI = 3.14159265;
// 2D low-discrepancy set: a Fibonacci lattice (i / n, fract(i / golden ratio))
vec2 lds(int i, int n) { return vec2((float(i) + 0.5) / float(n), fract(float(i) * 0.6180339887)); }
// Split-sum environment BRDF (Karis 2013): for each (n.v, roughness) the GGX
// lobe is integrated by importance-sampling half vectors; x scales F0 and y is
// added to it. The visibility term is the same height-correlated Smith function
// the direct lighting uses, so direct and image-based specular agree.
float visCorr(float nv, float nl, float alpha) {
  float a2 = alpha * alpha;
  return 0.5 / (nl * sqrt(nv * nv * (1.0 - a2) + a2) + nv * sqrt(nl * nl * (1.0 - a2) + a2) + 1e-5);
}
void main() {
  const int N = 512;                       // one-time bake; 128 taps were 6 % off at n.v 0.1, roughness 0.9
  float cv = max(vUv.x, 1e-3), alpha = vUv.y * vUv.y;
  vec3 view = vec3(sqrt(1.0 - cv * cv), 0.0, cv);
  vec2 sum = vec2(0.0);
  for (int i = 0; i < N; i++) {
    vec2 u = lds(i, N);
    float c2 = (1.0 - u.y) / (1.0 + (alpha * alpha - 1.0) * u.y);   // cos^2 of the half vector's polar angle
    float ch = sqrt(c2), sh = sqrt(max(1.0 - c2, 0.0)), az = 2.0 * PI * u.x;
    vec3 h = vec3(sh * cos(az), sh * sin(az), ch);
    float vh = dot(view, h);
    vec3 l = 2.0 * vh * h - view;
    if (l.z <= 0.0 || vh <= 0.0) continue;
    // BRDF x cos / pdf(l), with pdf(l) = D n.h / (4 v.h): the D terms cancel
    float w = 4.0 * visCorr(cv, l.z, alpha) * l.z * vh / max(ch, 1e-4);
    float k = clamp(1.0 - vh, 0.0, 1.0), fw = k * k * k * k * k;
    sum += vec2(1.0 - fw, fw) * w;
  }
  oColor = vec4(sum / float(N), 0.0, 1.0);
}`;

  const FS_SKY = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uEnvSpec, uLampShadow;
uniform mat4 uInvViewProj;
uniform vec3 uIblTint, uFogCol, uEye;
uniform vec4 uLightPos[16], uLightCol[16], uLightExt[16];
uniform int uLightCount;
uniform float uIblScale, uSkyLod, uFogDensity, uScatterG;
out vec4 oColor;
#pragma gf_pbr
#pragma gf_lighting
void main() {
  vec4 a = uInvViewProj * vec4(vUv * 2.0 - 1.0, 1.0, 1.0);
  vec4 b = uInvViewProj * vec4(vUv * 2.0 - 1.0, -1.0, 1.0);
  vec3 d = normalize(a.xyz / a.w - b.xyz / b.w);
  vec3 c = textureLod(uEnvSpec, equirectUv(d), uSkyLod).rgb * uIblTint * uIblScale;
  // the sky is seen through ~300 m of the same fog as the scene (it was a
  // fixed 55 % mix whatever the density), and lamps glow in that air too
  c = mix(c, uFogCol, 1.0 - exp(-uFogDensity * 300.0))
    + inScatter(uEye, d, 300.0, uLightPos, uLightCol, uLightExt, uLightCount, uLampShadow, uFogDensity, uScatterG);
  oColor = vec4(min(c, vec3(60000.0)), 1.0);
}`;

  const VS_RAIN = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
uniform mat4 uView, uProj, uCoverVP;
uniform vec3 uEye, uWind, uIblTint;
uniform vec3 uSH[9];
uniform vec4 uLightPos[16], uLightCol[16], uLightDir[16], uLightExt[16];
uniform int uLightCount;
uniform sampler2D uLampShadow, uCover;
uniform float uTime, uSpeed, uLen, uRadius, uPixel, uIblScale, uRainLight, uUseCover, uCoverBias, uScatterG;
out vec3 vCol; out vec2 vQ;
${GLSL_HASH}${CHUNK_LAMP}float h(float n) { return gfHash(uvec3(floatBitsToUint(n), 0x2Au, 0x3Bu)); }
const float PI = 3.14159265;
void main() {
  int id = gl_InstanceID, c = gl_VertexID;
  float fi = float(id);
  vec3 box = vec3(22.0, 11.0, 22.0);
  vec3 o = vec3(h(fi), h(fi + 0.37), h(fi + 0.71)) * box;
  float fall = uTime * uSpeed * (0.85 + 0.3 * h(fi + 2.1));
  vec3 p = vec3(mod(o.x - uEye.x + uWind.x * uTime, box.x), mod(o.y - fall, box.y), mod(o.z - uEye.z + uWind.z * uTime, box.z));
  p = p - vec3(box.x, 0.0, box.z) * 0.5 + vec3(uEye.x, uEye.y - box.y * 0.35, uEye.z);
  vec3 vel = normalize(vec3(uWind.x, -uSpeed, uWind.z));
  vec3 toEye = uEye - p;
  float de = max(length(toEye), 1e-3);
  // a drop is uRadius across; a streak narrower than a pixel would rasterise as
  // broken dots, so it is drawn at least ~1 px wide with its brightness scaled
  // by the coverage that widening costs (uPixel: metres per pixel at 1 m)
  float halfW = max(uRadius, 0.6 * de * uPixel), cover = uRadius / halfW;
  vec3 side = normalize(cross(vel, toEye / de)) * halfW;
  vec2 q = vec2(float(c & 1), float((c >> 1) & 1));
  vec3 w = p + side * (q.x * 2.0 - 1.0) + vel * uLen * q.y;
  vQ = q;
  gl_Position = uProj * uView * vec4(w, 1.0);
  float fade = smoothstep(0.0, 1.2, de) * (1.0 - smoothstep(10.0, 15.0, de));
  // no rain under a roof (or inside a wall), and none to light past the fade
  if (fade <= 0.0 || (uUseCover > 0.5 && coverTap(uCover, uCoverVP, p, uCoverBias) > 0.5)) {
    vCol = vec3(0.0); gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return;
  }
  // what a drop shows: the sky it refracts (about the mean sky radiance) plus
  // each lamp's illuminance times the droplet phase function toward the eye.
  // The eight most important lamps (packLights sorts them by importance at the
  // eye, and every drop is within 15 m of it); per vertex, so the loop is cheap
  vec3 l = uSH[0] * uIblTint * uIblScale;
  float g = uScatterG, g2 = g * g;
  for (int i = 0; i < 8; i++) {
    if (i >= uLightCount) break;
    vec3 d = uLightPos[i].xyz - p; float d2 = dot(d, d), dl = sqrt(d2 + 1e-6);
    float range = uLightPos[i].w;
    if (dl >= range) continue;
    float k = 1.0 - d2 * d2 / (range * range * range * range); k *= k;   // the surfaces' range window
    if (uLightCol[i].w > 0.5) k *= smoothstep(uLightDir[i].w, mix(uLightDir[i].w, 1.0, 0.35), dot(-d / dl, uLightDir[i].xyz));
    if (uLightExt[i].x >= 0.0 && k > 0.0) k *= lampShadow(uLampShadow, uLightExt[i].x, uLightPos[i].xyz, uLightPos[i].w, p, 1);
    float mu = dot(-d / dl, toEye / de);                 // lamp -> drop -> eye: 1 is straight through
    float ph = (1.0 - g2) / (4.0 * PI * pow(1.0 + g2 - 2.0 * g * mu, 1.5));
    l += uLightCol[i].rgb * k * ph / (d2 + 0.25);
  }
  vCol = l * (cover * fade * uRainLight);
}`;
  const FS_RAIN = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec3 vCol; in vec2 vQ;
out vec4 oColor;
void main() {
  // tent profile across the streak (mean 1/2, hence the 2), brighter head
  float edge = 2.0 * (1.0 - abs(vQ.x * 2.0 - 1.0));
  oColor = vec4(vCol * edge * (0.35 + 0.65 * vQ.y), 0.0);
}`;

  const VS_LINE = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aCol;
uniform mat4 uView, uProj;
out vec3 vCol;
void main() { vCol = aCol; gl_Position = uProj * uView * vec4(aPos, 1.0); }`;
  const FS_LINE = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec3 vCol;
out vec4 oColor;
void main() { oColor = vec4(vCol, 1.0); }`;

  const FS_BLOOM = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uSrc;
uniform vec2 uTexel;
uniform float uRadius;
out vec4 oColor;
void main() {
  // gaussian-weighted 13-tap, offsets along a golden spiral
  vec3 acc = texture(uSrc, vUv).rgb * 0.6;
  float sum = 0.6;
  for (int i = 0; i < 12; i++) {
    float t = float(i) + 1.0;
    float ang = t * 2.39996322972865;
    float rr = sqrt(t / 13.0);
    float w = exp(-t * 0.16);
    vec2 off = vec2(cos(ang), sin(ang)) * rr * uRadius * uTexel;
    acc += texture(uSrc, vUv + off).rgb * w;
    sum += w;
  }
  oColor = vec4(acc / sum, 1.0);
}`;

  const FS_BRIGHT = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uSrc;
uniform vec2 uTexel;
uniform float uThreshold, uExposure;
out vec4 oColor;
void main() {
  vec3 c = vec3(0.0);
  for (int y = 0; y < 2; y++) for (int x = 0; x < 2; x++) c += texture(uSrc, vUv + (vec2(float(x), float(y)) - 0.5) * uTexel).rgb;
  c *= 0.25 * uExposure;                   // bloom works on exposed values: the threshold is a display level
  // a NaN / Inf texel is dropped before min() sees it (some backends' min()
  // returns the other operand for a NaN), then hot texels are capped
  if (any(isnan(c)) || any(isinf(c))) c = vec3(0.0);
  c = min(c, vec3(1000.0));
  float l = max(c.r, max(c.g, c.b));
  // soft threshold, this engine's own curve: with e the excess over half the
  // threshold, e^2 / (e + t/2) rises from 0 with zero slope and approaches
  // l - t for bright texels
  float k = 0.5 * uThreshold, e = max(l - k, 0.0);
  float g = e * e / (e + k + 1e-5);
  oColor = vec4(c * g / max(l, 1e-4), 1.0);
}`;
  const FS_DOWN = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uSrc;
uniform vec2 uTexel;
out vec4 oColor;
void main() {
  vec3 c = texture(uSrc, vUv).rgb * 4.0;
  c += texture(uSrc, vUv + vec2(-1.0, -1.0) * uTexel).rgb + texture(uSrc, vUv + vec2(1.0, -1.0) * uTexel).rgb;
  c += texture(uSrc, vUv + vec2(-1.0, 1.0) * uTexel).rgb + texture(uSrc, vUv + vec2(1.0, 1.0) * uTexel).rgb;
  oColor = vec4(c / 8.0, 1.0);
}`;
  const FS_DOF = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uSrc, uDepth;
uniform vec2 uTexel;
uniform float uFocus, uBlur, uNear, uFar;
out vec4 oColor;
// NDC depth [0 near, 1 far] -> view z, with the same perspective a 2-sided
// reversed-Z-free camera uses (near at 0, far at 1)
float viewDepth(float nd, float near, float far) {
  return 2.0 * near * far / ((far + near) - (far - near) * nd);
}
// CoC: zero at focus, saturates to 1 far from it (near or far)
void main() {
  float nd = clamp(texture(uDepth, vUv).r, 0.0, 1.0);
  float z = viewDepth(nd, uNear, uFar);
  float coc = clamp(abs(1.0 / max(z, 0.01) - 1.0 / max(uFocus, 0.01)) / (1.0 / max(uFocus, 0.01)), 0.0, 1.0);
  float r = coc * uBlur;
  if (r < 0.5 || coc <= 0.0) { oColor = vec4(texture(uSrc, vUv).rgb, 1.0); return; }
  vec3 acc = texture(uSrc, vUv).rgb;
  float sum = 1.0;
  // golden-angle spiral, 12 taps, uniform disc coverage (Shechtman 2004)
  for (int i = 0; i < 12; i++) {
    float t = float(i) + 0.5;
    float ang = t * 2.39996322972865;
    float rr = sqrt(t / 12.0);
    vec2 off = vec2(cos(ang), sin(ang)) * rr * r * uTexel;
    acc += texture(uSrc, vUv + off).rgb;
    sum += 1.0;
  }
  oColor = vec4(acc / sum, 1.0);
}`;

  const FS_COMPOSITE = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uHdr, uBloom;
uniform vec3 uGrade, uLift, uGain;
uniform float uExposure, uBloomK, uTime, uVignette, uGrain, uAberration, uSaturation, uDistort;
out vec4 oColor;
${GLSL_HASH}vec3 aces(vec3 x) { return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0); }
void main() {
  vec2 c = vUv - 0.5;
  float r2 = dot(c, c);
  // barrel lens: corner samples are pushed outward, the centre is left alone
  vec2 uv = vUv + c * r2 * uDistort;
  vec3 hdr;
  if (uAberration > 0.0) {
    vec2 o = c * r2 * uAberration;
    hdr = vec3(texture(uHdr, uv + o).r, texture(uHdr, uv).g, texture(uHdr, uv - o).b);
  } else hdr = texture(uHdr, uv).rgb;
  // exposure (uExposure carries the EV100 calibration, see R.render), then the
  // already-exposed bloom
  vec3 col = aces(hdr * uExposure + texture(uBloom, uv).rgb * uBloomK);
  float l = dot(col, vec3(0.2126, 0.7152, 0.0722));
  col = mix(vec3(l), col, uSaturation);
  col = col * uGain + uLift * (1.0 - col);
  col *= uGrade;
  col *= 1.0 - uVignette * smoothstep(0.08, 0.55, r2);
  // sRGB encoding (IEC 61966-2-1), matching the decode of authored colours
  col = clamp(col, 0.0, 1.0);
  col = mix(col * 12.92, 1.055 * pow(col, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), col));
  float n = gfHash(uvec3(uvec2(gl_FragCoord.xy), floatBitsToUint(uTime)));
  col += (n - 0.5) * uGrain;
  oColor = vec4(col, dot(col, vec3(0.299, 0.587, 0.114)));
}`;

  // Edge anti-aliasing written for this engine: where the local luma contrast is
  // high, blur along the edge (perpendicular to a Sobel luma gradient) with a
  // weight that grows with the contrast; flat areas pass through untouched.
  const FS_FXAA = `#version 300 es
precision highp float;
precision highp int;
precision highp sampler2D;
in vec2 vUv;
uniform sampler2D uSrc;
uniform vec2 uTexel;
uniform float uOn;
out vec4 oColor;
float lumaAt(vec2 o) { return texture(uSrc, vUv + o * uTexel).a; }
void main() {
  vec4 m = texture(uSrc, vUv);
  if (uOn < 0.5) { oColor = vec4(m.rgb, 1.0); return; }
  float n = lumaAt(vec2(0.0, 1.0)), s = lumaAt(vec2(0.0, -1.0)), e = lumaAt(vec2(1.0, 0.0)), w = lumaAt(vec2(-1.0, 0.0));
  float ne = lumaAt(vec2(1.0, 1.0)), nw = lumaAt(vec2(-1.0, 1.0)), se = lumaAt(vec2(1.0, -1.0)), sw = lumaAt(vec2(-1.0, -1.0));
  float lo = min(m.a, min(min(n, s), min(e, w))), hi = max(m.a, max(max(n, s), max(e, w)));
  float contrast = hi - lo;
  vec2 g = vec2((ne + 2.0 * e + se) - (nw + 2.0 * w + sw), (nw + 2.0 * n + ne) - (sw + 2.0 * s + se));
  if (contrast < max(0.05, hi * 0.15) || dot(g, g) < 1e-8) { oColor = vec4(m.rgb, 1.0); return; }
  vec2 t = normalize(vec2(-g.y, g.x)) * uTexel;          // along the edge
  vec3 near = texture(uSrc, vUv + t * 0.75).rgb + texture(uSrc, vUv - t * 0.75).rgb;
  vec3 far = texture(uSrc, vUv + t * 1.75).rgb + texture(uSrc, vUv - t * 1.75).rgb;
  vec3 blur = (m.rgb * 2.0 + near * 1.5 + far * 0.5) / 6.0;
  float k = clamp((contrast - 0.05) * 4.0, 0.0, 1.0) * 0.85;
  oColor = vec4(mix(m.rgb, blur, k), 1.0);
}`;

  function splice(src) {
    return src.replace("#pragma gf_pbr", CHUNK_PBR).replace("#pragma gf_lighting", CHUNK_LIGHT);
  }

  // --------------------------------------------------------- skeletons ----
  // The Biped rig (original, CC0-1.0): bone X runs along the bone, the character faces
  // +Z with its left side on +X. Poses are written as character-space
  // rotations at each joint pivot and converted to the joint's local frame.
  const AX = { X: [1, 0, 0], Y: [0, 1, 0], Z: [0, 0, 1] };

  function buildSkeleton(json, accessor, skinIdx) {
    const skin = json.skins[skinIdx];
    const nodes = json.nodes;
    const parentOf = new Map();
    nodes.forEach((n, i) => (n.children || []).forEach((c) => parentOf.set(c, i)));
    const joints = skin.joints;
    const jointIndex = new Map(joints.map((n, i) => [n, i]));
    const ibmA = accessor(skin.inverseBindMatrices).data;
    const n = joints.length;
    const local = [], parent = [], restGlobal = [], ibm = [], names = [];
    for (let j = 0; j < n; j++) {
      const node = nodes[joints[j]];
      names.push(node.name || `joint${j}`);
      local.push(M.trs(node.translation || [0, 0, 0], node.rotation || [0, 0, 0, 1], node.scale || [1, 1, 1]));
      let p = parentOf.get(joints[j]);
      while (p !== undefined && !jointIndex.has(p)) p = parentOf.get(p);
      parent.push(p === undefined ? -1 : jointIndex.get(p));
      ibm.push(new Float32Array(ibmA.buffer, ibmA.byteOffset + j * 64, 16).slice());
    }
    // topological order (parents first)
    const order = [], seen = new Uint8Array(n);
    const visit = (j) => { if (seen[j]) return; if (parent[j] >= 0) visit(parent[j]); seen[j] = 1; order.push(j); };
    for (let j = 0; j < n; j++) visit(j);
    for (const j of order) restGlobal[j] = parent[j] >= 0 ? M.mul(restGlobal[parent[j]], local[j]) : local[j];
    const byName = new Map(names.map((nm, i) => [nm.replace(/^Bip01\s*/, "").replace(/\s+/g, ""), i]));
    return { n, local, parent, restGlobal, ibm, names, order, byName,
             restRot: restGlobal.map((g) => M.rot3(g)), restRotInv: restGlobal.map((g) => M.invert(M.rot3(g))) };
  }

  // pose parameters -> skin matrices (Float32Array n*16)
  function poseSkeleton(sk, p, out) {
    const rot = new Map();       // joint -> character-space rotation matrix
    const add = (name, axis, angle) => {
      const j = sk.byName.get(name);
      if (j === undefined || !angle) return;
      const r = M.rotAxis(AX[axis], angle);
      rot.set(j, rot.has(j) ? M.mul(r, rot.get(j)) : r);
    };
    const st = p.state || "idle", ph = p.phase || 0, sp = Math.min(1, (p.speed || 0) / 6.0);
    const aimP = p.aimPitch || 0, t = p.time || 0;
    const moving = st === "walk" || st === "run";
    // the gait is a continuum, not a step: walk -> sprint ramps the swing, the
    // forward lean and the bob amplitude with the speed, so a guard drifting
    // across the threshold does not snap between two poses mid-frame
    const gait = Math.max(0, Math.min(1, (sp - 0.05) / 0.95));   // 0 at ~0.3 m/s, 1 at full sprint
    const swing = moving ? (0.48 + 0.30 * gait) : 0;
    const armed = p.armed !== false;
    // arms down out of the A-pose
    add("LUpperArm", "Z", -0.62); add("RUpperArm", "Z", 0.62);
    add("LForearm", "X", -0.25); add("RForearm", "X", -0.25);
    if (moving) {
      const s = Math.sin(ph), c2 = Math.cos(ph);
      add("LThigh", "X", -swing * s); add("RThigh", "X", swing * s);
      add("LCalf", "X", swing * 1.3 * Math.max(0, Math.sin(ph - 1.2)) + 0.12);
      add("RCalf", "X", swing * 1.3 * Math.max(0, Math.sin(ph + Math.PI - 1.2)) + 0.12);
      add("LFoot", "X", swing * 0.4 * s); add("RFoot", "X", -swing * 0.4 * s);
      add("Spine", "Y", 0.10 * s * swing); add("Spine", "X", 0.05 + 0.11 * gait);
      if (!armed) { add("LUpperArm", "X", swing * 0.7 * s); add("RUpperArm", "X", -swing * 0.7 * s); }
      out.bob = Math.abs(c2) * (0.025 + 0.025 * gait);
    } else {
      add("Spine1", "X", 0.015 * Math.sin(t * 1.6));          // breathing
      add("Pelvis", "Z", 0.02 * Math.sin(t * 0.4));             // weight shift
      out.bob = 0;
    }
    if (st === "dead") {
      add("LUpperArm", "Z", 0.35); add("RUpperArm", "Z", -0.35); add("LThigh", "Z", 0.12); add("RThigh", "Z", -0.12);
      add("Head", "Y", 0.5);
    } else if (armed && (st === "aim" || p.alert || moving)) {
      // rifle at the ready / aimed: right hand on the grip, left on the handguard.
      // A negative X turn raises a hanging arm forwards; +Y swings the right arm
      // in towards the centre line, -Y the left.
      const k = st === "aim" ? 1.0 : 0.62;
      add("RUpperArm", "X", -0.95 * k); add("RUpperArm", "Y", 0.30 * k); add("RForearm", "X", -1.35 * k);
      add("LUpperArm", "X", -1.20 * k); add("LUpperArm", "Y", -0.55 * k); add("LForearm", "X", -0.95 * k);
      add("Spine2", "X", -aimP * 0.6); add("Head", "X", -aimP * 0.4); add("Spine1", "Y", 0.15 * k);
    }
    if (p.crouch) { add("LThigh", "X", -1.0); add("RThigh", "X", -1.0); add("LCalf", "X", 1.7); add("RCalf", "X", 1.7);
      add("LFoot", "X", -0.7); add("RFoot", "X", -0.7); add("Spine", "X", 0.3); out.bob = (out.bob || 0) - 0.42; }
    if (p.hit > 0) add("Spine1", "X", -0.35 * p.hit);
    const glob = new Array(sk.n);
    for (const j of sk.order) {
      let l = sk.local[j];
      const r = rot.get(j);
      if (r) l = M.mul(l, M.mul(sk.restRotInv[j], M.mul(r, sk.restRot[j])));
      glob[j] = sk.parent[j] >= 0 ? M.mul(glob[sk.parent[j]], l) : l;
    }
    for (let j = 0; j < sk.n; j++) out.skin.set(M.mul(glob[j], sk.ibm[j]), j * 16);
    out.glob = glob;
    return out;
  }

  // ------------------------------------------------------------ create ----
  function create(gl, opts) {
    const o = opts || {};
    const R = { ok: false, reason: "", stats: { draws: 0, tris: 0, lights: 0, characters: 0 }, models: {}, env: null,
                toggles: { shadows: true, ssao: true, bloom: true, ibl: true, rain: true, normalMaps: true, fxaa: true, skinning: true,
                           characters: true, detail: true, grade: true, lampShadows: true, cover: true, dof: true, lens: true },
                // Photometric calibration. One HDR unit is unitNits cd/m^2 and a
                // light of intensity 1 is unitNits candela, so the studio's
                // numbers keep their meaning: a lantern (intensity 9, colour
                // luminance 0.73) is ~80 cd (~1000 lm), 13 lux on the ground
                // under it (EN 13201 P-classes: 2-15 lux); a FLAG.light box ~38 cd.
                //   sky:  iblScale makes the overcast city sky (and the lamp
                //         bounce this renderer has no GI for) ~1.8 lux on the ground
                //   moon: a full moon through thin cloud, ~0.13 lux
                //   exposure: EV100 1.75 (lit wet asphalt ~0.2 cd/m^2 gives
                //         ~1.5; a quarter stop less keeps a point-blank muzzle
                //         flash from washing the frame out), scale
                //         1 / (1.2 * 2^EV100) (Lagarde & de Rousiers 2014);
                //         `exposure` is a plain multiplier on top
                //   fog:  0.004 /m, visibility 3.912 / sigma ~ 1 km (rain and
                //         light mist); fogCol null = airlight from the sky's SH
                //   scatterG: droplet phase function anisotropy (forward)
                //   emissiveGain: emitted radiance = albedo x emissive x gain
                //         (HDR units). 2 units = 24 cd/m^2, which at EV100 1.75
                //         puts an emitter at ~6x its albedo on screen, as the old
                //         law's k = 6 did at the old exposure of 1.0
                look: { unitNits: 12, ev100: 1.75, exposure: 1.0, iblScale: 0.05, iblTint: [0.62, 0.72, 1.0],
                        sunDir: [0.25, -0.9, 0.35], sunCol: [0.010, 0.012, 0.017], fogCol: null, fogDensity: 0.004,
                        scatterG: 0.5, wet: 1.0, emissiveGain: 2.0,
                        bloom: 0.055, threshold: 1.1, vignette: 0.42, grain: 0.022, aberration: 0.006,
                        saturation: 0.86, lift: [0.0008, 0.0012, 0.0022], gain: [1.02, 1.0, 0.97],
                        // cinematic finishing
                        dof: 1.0, dofFocus: 2.5, dofBlur: 9.0, distortion: 0.045,
                        // rain: 2-3 mm drops fall at 6.5-8 m/s (Gunn & Kinzer 1949); a
                        // streak is speed x exposure time (1/60 s); drops ~2 mm across
                        rainCount: 8000, rainSpeed: 7.2, rainShutter: 1 / 60, rainDrop: 0.002, rainLight: 1.0 },
                M, V, parseGlb, decodeHdr, shFromEquirect, poseSkeleton };
    if (!gl || typeof gl.createShader !== "function") { R.reason = "no WebGL2 context"; return R; }
    // every colour target is 16-bit float: either extension makes RGBA16F /
    // RG16F renderable (the framebuffer completeness check is the real gate)
    const ext = gl.getExtension && (gl.getExtension("EXT_color_buffer_float") || gl.getExtension("EXT_color_buffer_half_float"));
    if (!ext) { R.reason = "neither EXT_color_buffer_float nor EXT_color_buffer_half_float (HDR targets need one)"; return R; }
    gl.getExtension("OES_texture_float_linear");

    const compile = (vs, fs, name) => {
      const mk = (type, src) => {
        const s = gl.createShader(type);
        gl.shaderSource(s, src); gl.compileShader(s);
        if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(`${name}: ${gl.getShaderInfoLog(s)}`);
        return s;
      };
      const p = gl.createProgram();
      gl.attachShader(p, mk(gl.VERTEX_SHADER, splice(vs)));
      gl.attachShader(p, mk(gl.FRAGMENT_SHADER, splice(fs)));
      gl.linkProgram(p);
      if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(`${name} link: ${gl.getProgramInfoLog(p)}`);
      const cache = new Map();
      p.u = (nm) => { if (!cache.has(nm)) cache.set(nm, gl.getUniformLocation(p, nm)); return cache.get(nm); };
      return p;
    };
    let P;
    try {
      P = {
        box: compile(VS_BOX, FS_BOX, "box"), mesh: compile(VS_MESH, FS_MESH, "mesh"),
        boxDepth: compile(VS_BOX_DEPTH, FS_DEPTH, "boxDepth"), meshDepth: compile(VS_MESH_DEPTH, FS_MESH_DEPTH, "meshDepth"),
        ssao: compile(VS_FS, FS_SSAO, "ssao"), blurAo: compile(VS_FS, FS_BLUR_AO, "blurAo"),
        prefilter: compile(VS_FS, FS_PREFILTER, "prefilter"), brdf: compile(VS_FS, FS_BRDF, "brdf"),
        bake: compile(VS_FS, FS_BAKE, "bake"),
        sky: compile(VS_FS, FS_SKY, "sky"), rain: compile(VS_RAIN, FS_RAIN, "rain"), line: compile(VS_LINE, FS_LINE, "line"),
        bright: compile(VS_FS, FS_BRIGHT, "bright"), down: compile(VS_FS, FS_DOWN, "down"),
        composite: compile(VS_FS, FS_COMPOSITE, "composite"), fxaa: compile(VS_FS, FS_FXAA, "fxaa"),
        dof: compile(VS_FS, FS_DOF, "dof"), bloom: compile(VS_FS, FS_BLOOM, "bloom"),
      };
    } catch (e) { R.reason = e.message; return R; }
    R.programs = P;

    // ---- textures / targets -------------------------------------------
    const tex2d = (w, h, ifmt, fmt, type, filter, data, wrap) => {
      const t = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, t);
      gl.texImage2D(gl.TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, data || null);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter === gl.LINEAR_MIPMAP_LINEAR ? gl.LINEAR : filter);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, wrap || gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, wrap || gl.CLAMP_TO_EDGE);
      gl.bindTexture(gl.TEXTURE_2D, null);
      return t;
    };
    const fbo = (color, depth, level) => {
      const f = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, f);
      if (color) gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, color, level || 0);
      if (depth) gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.TEXTURE_2D, depth, 0);
      const st = gl.checkFramebufferStatus(gl.FRAMEBUFFER);
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      if (st !== gl.FRAMEBUFFER_COMPLETE) throw new Error(`framebuffer incomplete (0x${(st >>> 0).toString(16)})`);
      return { fb: f, color, depth };
    };
    const solid = (rgba, srgb) => tex2d(1, 1, srgb ? gl.SRGB8_ALPHA8 : gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE, gl.NEAREST, new Uint8Array(rgba), gl.REPEAT);
    // mr: a glTF material without a metallicRoughnessTexture uses its factors
    // as they are (the texture counts as 1.0), hence white
    const T = { white: solid([255, 255, 255, 255], true), flat: solid([128, 128, 255, 255]), mr: solid([255, 255, 255, 255]) };
    R.textures = T;

    const SHADOW = 2048;
    const shadowDepth = tex2d(SHADOW, SHADOW, gl.DEPTH_COMPONENT24, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, gl.NEAREST);
    const shadowF = fbo(null, shadowDepth);
    // lamp shadow atlas (6 faces x LAMP_SLOTS lamps) and the overhead cover map
    const lampDepth = tex2d(6 * LAMP_TILE, LAMP_SLOTS * LAMP_TILE, gl.DEPTH_COMPONENT24, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, gl.NEAREST);
    const lampF = fbo(null, lampDepth);
    const coverDepth = tex2d(COVER_RES, COVER_RES, gl.DEPTH_COMPONENT24, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, gl.NEAREST);
    const coverF = fbo(null, coverDepth);
    // what each depth map last drew: a pass whose inputs are unchanged is skipped
    const depthCache = { moon: "", cover: "", lamp: new Array(LAMP_SLOTS).fill("") };

    const brdfTex = tex2d(128, 128, gl.RG16F, gl.RG, gl.HALF_FLOAT, gl.LINEAR);
    const brdfF = fbo(brdfTex, null);
    const UNITS = 12;                                     // texture units the renderer uses (0-11)
    const unbindAll = () => { for (let u = 0; u < UNITS; u++) { gl.activeTexture(gl.TEXTURE0 + u); gl.bindTexture(gl.TEXTURE_2D, null); } gl.activeTexture(gl.TEXTURE0); };
    const fsDraw = () => { gl.bindVertexArray(fsVao); gl.drawArrays(gl.TRIANGLES, 0, 3); R.stats.draws++; };
    const fsVao = gl.createVertexArray();
    unbindAll();
    gl.bindFramebuffer(gl.FRAMEBUFFER, brdfF.fb);
    gl.viewport(0, 0, 128, 128);
    gl.disable(gl.DEPTH_TEST); gl.disable(gl.BLEND);
    gl.useProgram(P.brdf);
    fsDraw();
    // detail atlas: 512^2 RGBA8, mip-mapped, repeating
    const DET = 512;
    const detailTex = tex2d(DET, DET, gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE, gl.LINEAR, null, gl.REPEAT);
    const detailF = fbo(detailTex, null);
    unbindAll();
    gl.bindFramebuffer(gl.FRAMEBUFFER, detailF.fb);
    gl.viewport(0, 0, DET, DET);
    gl.useProgram(P.bake);
    fsDraw();
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    gl.deleteFramebuffer(detailF.fb);
    gl.bindTexture(gl.TEXTURE_2D, detailTex);
    gl.generateMipmap(gl.TEXTURE_2D);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    const afx = gl.getExtension("EXT_texture_filter_anisotropic");
    if (afx) gl.texParameterf(gl.TEXTURE_2D, afx.TEXTURE_MAX_ANISOTROPY_EXT, 8);
    gl.bindTexture(gl.TEXTURE_2D, null);
    T.detail = detailTex;

    // default environment until the HDRI decodes: a dim neutral sky
    let envTex = null, envLevels = 1, envSH = new Float32Array(27);
    envSH[0] = envSH[1] = envSH[2] = 0.3;
    const envFallback = tex2d(4, 2, gl.RGBA16F, gl.RGBA, gl.HALF_FLOAT, gl.LINEAR);
    envTex = envFallback;

    R.setEnvironment = (hdrBytes) => {
      const env = decodeHdr(b64(hdrBytes));
      envSH = shFromEquirect(env);
      const w = env.w, h = env.h;
      const rgba = new Float32Array(w * h * 4);
      for (let i = 0; i < w * h; i++) { rgba[i * 4] = env.data[i * 3]; rgba[i * 4 + 1] = env.data[i * 3 + 1]; rgba[i * 4 + 2] = env.data[i * 3 + 2]; rgba[i * 4 + 3] = 1; }
      const src = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, src);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA16F, w, h, 0, gl.RGBA, gl.FLOAT, rgba);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.generateMipmap(gl.TEXTURE_2D);
      gl.bindTexture(gl.TEXTURE_2D, null);
      // prefiltered radiance: 6 roughness levels in the mip chain of a 512x256 map
      const PW = 512, PH = 256, LEVELS = 6;
      const pre = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, pre);
      gl.texStorage2D(gl.TEXTURE_2D, LEVELS, gl.RGBA16F, PW, PH);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.bindTexture(gl.TEXTURE_2D, null);
      gl.useProgram(P.prefilter);
      gl.disable(gl.DEPTH_TEST); gl.disable(gl.BLEND);
      for (let lv = 0; lv < LEVELS; lv++) {
        const f = fbo(pre, null, lv);
        unbindAll();
        gl.bindFramebuffer(gl.FRAMEBUFFER, f.fb);
        gl.viewport(0, 0, Math.max(1, PW >> lv), Math.max(1, PH >> lv));
        gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, src);
        gl.uniform1i(P.prefilter.u("uSrc"), 0);
        gl.uniform1f(P.prefilter.u("uRough"), lv / (LEVELS - 1));
        gl.uniform1f(P.prefilter.u("uSrcLod"), Math.min(Math.log2(w / PW) + lv, 9));
        fsDraw();
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        gl.deleteFramebuffer(f.fb);
      }
      unbindAll();
      gl.deleteTexture(src);
      envTex = pre; envLevels = LEVELS;
      R.env = { w, h, sh: Array.from(envSH), levels: LEVELS };
      return R.env;
    };

    // ---- size-dependent targets ---------------------------------------
    let W = 0, H = 0, tg = null;
    const resize = (w, h) => {
      if (w === W && h === H && tg) return;
      W = w; H = h;
      if (tg) { for (const t of tg.textures) gl.deleteTexture(t); for (const f of tg.fbos) gl.deleteFramebuffer(f.fb); }
      const textures = [], fbos = [];
      const keepT = (t) => { textures.push(t); return t; }, keepF = (f) => { fbos.push(f); return f; };
      const depth = keepT(tex2d(w, h, gl.DEPTH_COMPONENT24, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, gl.NEAREST));
      const hdr = keepT(tex2d(w, h, gl.RGBA16F, gl.RGBA, gl.HALF_FLOAT, gl.LINEAR));
      const hw = Math.max(1, w >> 1), hh = Math.max(1, h >> 1);
      const ao = keepT(tex2d(hw, hh, gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE, gl.LINEAR));
      const ao2 = keepT(tex2d(hw, hh, gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE, gl.LINEAR));
      const ldr = keepT(tex2d(w, h, gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE, gl.LINEAR));
      const dofTex = keepT(tex2d(w, h, gl.RGBA16F, gl.RGBA, gl.HALF_FLOAT, gl.LINEAR));
      const dofDepth = keepT(tex2d(w, h, gl.DEPTH_COMPONENT24, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, gl.NEAREST));
      const bloom = [];
      for (let i = 0; i < 5; i++) {
        const bw = Math.max(1, w >> (i + 1)), bh = Math.max(1, h >> (i + 1));
        const t = keepT(tex2d(bw, bh, gl.RGBA16F, gl.RGBA, gl.HALF_FLOAT, gl.LINEAR));
        bloom.push({ t, w: bw, h: bh, f: keepF(fbo(t, null)) });
      }
      tg = { textures, fbos, depth, hdr, ao, ao2, ldr, dof: dofTex, dofDepth, bloom, hw, hh,
             pre: keepF(fbo(null, depth)), main: keepF(fbo(hdr, depth)), aoF: keepF(fbo(ao, null)),
             ao2F: keepF(fbo(ao2, null)), ldrF: keepF(fbo(ldr, null)), dofF: keepF(fbo(dofTex, dofDepth)) };
    };

    // ---- models --------------------------------------------------------
    // one row of 128 joints x 4 texels per skinned character; grows on demand
    let boneRows = 16;
    let boneTex = tex2d(4 * 128, boneRows, gl.RGBA32F, gl.RGBA, gl.FLOAT, gl.NEAREST);
    let boneData = new Float32Array(4 * 128 * boneRows * 4);

    const decodeImage = (img, cb) => {
      if (typeof createImageBitmap !== "function" || typeof Blob !== "function") return false;
      createImageBitmap(new Blob([img.bytes], { type: img.mime }), { imageOrientation: "none", premultiplyAlpha: "none",
        colorSpaceConversion: "none" }).then(cb).catch(() => {});
      return true;
    };

    R.loadModel = (name, bytes, mopts) => {
      const mo = mopts || {};
      const g = parseGlb(b64(bytes));
      const j = g.json;
      const textures = (j.textures || []).map(() => null);
      const pending = [];
      const texFor = (info, srgb, fallback) => {
        if (!info) return () => fallback;
        const idx = info.index;
        if (textures[idx] === null) {
          textures[idx] = fallback;
          const img = g.image(j.textures[idx].source);
          pending.push(idx);
          decodeImage(img, (bmp) => {
            const t = gl.createTexture();
            gl.bindTexture(gl.TEXTURE_2D, t);
            gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
            gl.texImage2D(gl.TEXTURE_2D, 0, srgb ? gl.SRGB8_ALPHA8 : gl.RGBA8, gl.RGBA, gl.UNSIGNED_BYTE, bmp);
            gl.generateMipmap(gl.TEXTURE_2D);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.REPEAT);
            gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.REPEAT);
            const af = gl.getExtension("EXT_texture_filter_anisotropic");
            if (af) gl.texParameterf(gl.TEXTURE_2D, af.TEXTURE_MAX_ANISOTROPY_EXT, 8);
            gl.bindTexture(gl.TEXTURE_2D, null);
            textures[idx] = t;
            model.texturesReady++;
          });
        }
        return () => textures[idx];
      };
      const mats = (j.materials || [{}]).map((m) => {
        const pbr = m.pbrMetallicRoughness || {};
        return {
          name: m.name || "", base: texFor(pbr.baseColorTexture, true, T.white),
          normal: texFor(m.normalTexture, false, T.flat), mr: texFor(pbr.metallicRoughnessTexture, false, T.mr),
          em: texFor(m.emissiveTexture, true, T.white),
          tint: (pbr.baseColorFactor || [1, 1, 1, 1]).slice(0, 3), roughF: pbr.roughnessFactor ?? 1, metalF: pbr.metallicFactor ?? 1,
          alphaCut: m.alphaMode === "MASK" ? (m.alphaCutoff ?? 0.5) : 0.0, emissive: m.emissiveFactor || [0, 0, 0],
          hasNormal: !!m.normalTexture,
        };
      });
      // node world matrices (static part of the hierarchy)
      const nodeMat = new Array(j.nodes.length);
      const parentOf = new Map();
      j.nodes.forEach((n, i) => (n.children || []).forEach((c) => parentOf.set(c, i)));
      const local = (n) => n.matrix ? new Float32Array(n.matrix) : M.trs(n.translation || [0, 0, 0], n.rotation || [0, 0, 0, 1], n.scale || [1, 1, 1]);
      const world = (i) => { if (!nodeMat[i]) { const p = parentOf.get(i); nodeMat[i] = p === undefined ? local(j.nodes[i]) : M.mul(world(p), local(j.nodes[i])); } return nodeMat[i]; };
      const draws = [], bufCache = new Map();
      let tris = 0, bmin = [Infinity, Infinity, Infinity], bmax = [-Infinity, -Infinity, -Infinity];
      j.nodes.forEach((node, ni) => {
        if (node.mesh === undefined) return;
        const skinned = node.skin !== undefined;
        for (const prim of j.meshes[node.mesh].primitives) {
          const vao = gl.createVertexArray();
          gl.bindVertexArray(vao);
          const attr = (nm, loc, integer) => {
            if (prim.attributes[nm] === undefined) return null;
            const ai = prim.attributes[nm];
            if (!bufCache.has(ai)) {
              const acc = g.accessor(ai), buf = gl.createBuffer();
              gl.bindBuffer(gl.ARRAY_BUFFER, buf);
              gl.bufferData(gl.ARRAY_BUFFER, acc.data, gl.STATIC_DRAW);
              bufCache.set(ai, { acc, buf });
            }
            const { acc: a, buf: b } = bufCache.get(ai);
            gl.bindBuffer(gl.ARRAY_BUFFER, b);
            gl.enableVertexAttribArray(loc);
            const type = { 5126: gl.FLOAT, 5121: gl.UNSIGNED_BYTE, 5123: gl.UNSIGNED_SHORT, 5125: gl.UNSIGNED_INT }[a.type];
            if (integer) gl.vertexAttribIPointer(loc, a.n, type, 0, 0);
            else gl.vertexAttribPointer(loc, a.n, type, a.normalized, 0, 0);
            return a;
          };
          const pos = attr("POSITION", 0);
          attr("NORMAL", 1); attr("TEXCOORD_0", 2);
          const tan = attr("TANGENT", 3);
          if (skinned) { attr("JOINTS_0", 4, true); attr("WEIGHTS_0", 5); }
          const idx = g.accessor(prim.indices);
          const ib = gl.createBuffer();
          gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, ib);
          gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, idx.data, gl.STATIC_DRAW);
          gl.bindVertexArray(null);
          const wm = skinned ? M.ident() : world(ni);
          for (let k = 0; k < pos.count; k++) {
            const p = M.apply(wm, [pos.data[k * 3], pos.data[k * 3 + 1], pos.data[k * 3 + 2]]);
            for (let c = 0; c < 3; c++) { bmin[c] = Math.min(bmin[c], p[c]); bmax[c] = Math.max(bmax[c], p[c]); }
          }
          draws.push({ vao, count: idx.count, type: idx.type === 5125 ? gl.UNSIGNED_INT : gl.UNSIGNED_SHORT,
                       mat: mats[prim.material || 0] || mats[0], node: wm, skinned, hasTangent: !!tan });
          tris += idx.count / 3;
        }
      });
      const sk = (j.skins && j.skins.length) ? buildSkeleton(j, g.accessor, 0) : null;
      const model = { name, draws, skeleton: sk, tris, bmin, bmax, texturesTotal: pending.length, texturesReady: 0,
                      height: bmax[1] - bmin[1], fit: mo.height ? mo.height / (bmax[1] - bmin[1]) : 1, json: j };
      R.models[name] = model;
      return model;
    };

    R.pose = (name, params) => {
      const m = R.models[name];
      if (!m || !m.skeleton) return null;
      return poseSkeleton(m.skeleton, params || {}, { skin: new Float32Array(m.skeleton.n * 16) });
    };

    // ---- per-frame helpers -------------------------------------------
    const lineVao = gl.createVertexArray(), lineVbo = gl.createBuffer();
    gl.bindVertexArray(lineVao);
    gl.bindBuffer(gl.ARRAY_BUFFER, lineVbo);
    gl.bufferData(gl.ARRAY_BUFFER, 4096 * 6 * 4, gl.DYNAMIC_DRAW);
    gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 24, 0);
    gl.enableVertexAttribArray(1); gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 24, 12);
    gl.bindVertexArray(null);
    const rainVao = gl.createVertexArray();

    // per-frame values shared by the passes (set at the top of R.render)
    const frame = { coverVP: M.ident(), shadowBias: 0.0005 };
    const iblNow = () => (R.toggles.ibl ? R.look.iblScale : 0.0);
    // the fog's airlight: fog scatters the light arriving from every direction,
    // whose mean is the DC term of the sky's SH irradiance / pi (envSH[0..2])
    const fogColour = () => R.look.fogCol ||
      [0, 1, 2].map((c) => Math.max(0, envSH[c]) * R.look.iblTint[c] * iblNow());
    // lamps, lamp atlas and fog: everything inScatter() reads
    const setScatter = (p, f, lights) => {
      gl.uniform3fv(p.u("uEye"), f.eye);
      gl.uniform4fv(p.u("uLightPos[0]"), lights.pos);
      gl.uniform4fv(p.u("uLightCol[0]"), lights.col);
      gl.uniform4fv(p.u("uLightDir[0]"), lights.dir);
      gl.uniform4fv(p.u("uLightExt[0]"), lights.ext);
      gl.uniform1i(p.u("uLightCount"), lights.n);
      gl.uniform3fv(p.u("uFogCol"), fogColour());
      gl.uniform1f(p.u("uFogDensity"), R.look.fogDensity);
      gl.uniform1f(p.u("uScatterG"), R.look.scatterG);
      gl.activeTexture(gl.TEXTURE10); gl.bindTexture(gl.TEXTURE_2D, lampDepth); gl.uniform1i(p.u("uLampShadow"), 10);
    };
    const setCover = (p) => {
      gl.uniformMatrix4fv(p.u("uCoverVP"), false, frame.coverVP);
      gl.uniform1f(p.u("uCoverBias"), 0.15 / (COVER_FAR - COVER_NEAR));     // 15 cm of clearance
      gl.uniform1f(p.u("uUseCover"), R.toggles.cover ? 1 : 0);
      gl.activeTexture(gl.TEXTURE11); gl.bindTexture(gl.TEXTURE_2D, coverDepth); gl.uniform1i(p.u("uCover"), 11);
    };
    const setLighting = (p, f, lights) => {
      setScatter(p, f, lights);
      setCover(p);
      gl.uniform3fv(p.u("uSunDir"), V.norm(R.look.sunDir));
      gl.uniform3fv(p.u("uSunCol"), R.look.sunCol);
      gl.uniform3fv(p.u("uIblTint"), R.look.iblTint);
      gl.uniform3fv(p.u("uSH[0]"), envSH);
      gl.uniformMatrix4fv(p.u("uShadowVP"), false, f.shadowVP);
      gl.uniform2f(p.u("uViewport"), W, H);
      gl.uniform1f(p.u("uWet"), R.look.wet * (f.rain ?? 1));
      gl.uniform1f(p.u("uEnvMaxLod"), envLevels - 1);
      gl.uniform1f(p.u("uIblScale"), iblNow());
      gl.uniform1f(p.u("uShadowTexel"), 1 / SHADOW);
      gl.uniform1f(p.u("uShadowBias"), frame.shadowBias);
      gl.uniform1f(p.u("uEmissiveGain"), R.look.emissiveGain);
      gl.uniform1f(p.u("uUseAO"), R.toggles.ssao ? 1 : 0);
      gl.uniform1f(p.u("uUseShadow"), R.toggles.shadows ? 1 : 0);
      gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, shadowDepth); gl.uniform1i(p.u("uShadow"), 0);
      gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, envTex); gl.uniform1i(p.u("uEnvSpec"), 1);
      gl.activeTexture(gl.TEXTURE2); gl.bindTexture(gl.TEXTURE_2D, brdfTex); gl.uniform1i(p.u("uBrdf"), 2);
      gl.activeTexture(gl.TEXTURE3); gl.bindTexture(gl.TEXTURE_2D, tg.ao); gl.uniform1i(p.u("uAO"), 3);
    };

    // The 16 most important lights (near and strong first). ext.x is the lamp
    // atlas slot from slotOf (Map light -> slot), ext.y the source radius: the
    // studio may pass `radius` (m); a lantern mantle or fixture is ~8 cm.
    const packLights = (list, eye, slotOf) => {
      const sorted = list.slice().sort((a, b) => (V.len(V.sub(a.pos, eye)) / Math.sqrt(a.intensity || 1)) -
                                               (V.len(V.sub(b.pos, eye)) / Math.sqrt(b.intensity || 1))).slice(0, 16);
      const pos = new Float32Array(64), col = new Float32Array(64), dir = new Float32Array(64), ext = new Float32Array(64);
      sorted.forEach((l, i) => {
        pos.set([l.pos[0], l.pos[1], l.pos[2], l.range || 12], i * 4);
        const k = l.intensity || 1;
        // w: 1 spot, 0 point, -1 point that lights surfaces but not the fog (a
        // muzzle flash 0.9 m from the eye would fill every pixel's in-scatter)
        col.set([l.col[0] * k, l.col[1] * k, l.col[2] * k, l.type === "spot" ? 1 : (l.scatter === false ? -1 : 0)], i * 4);
        const d = l.dir ? V.norm(l.dir) : [0, -1, 0];
        dir.set([d[0], d[1], d[2], l.cone ?? 0.8], i * 4);
        const slot = slotOf && slotOf.has(l) ? slotOf.get(l) : -1;
        ext.set([slot, Math.max(0, l.radius ?? (l.type === "spot" ? 0.04 : 0.08)), 0, 0], i * 4);
      });
      return { pos, col, dir, ext, n: sorted.length, sorted };
    };
    // a lamp earns an atlas slot when it can throw a shadow the eye can see: not
    // a flash light (scatter false, at the eye) and not within 1 m of the eye
    const lampSlots = (lights, eye) => {
      const slotOf = new Map();
      if (!R.toggles.lampShadows) return slotOf;
      for (const l of lights.sorted) {
        if (slotOf.size >= LAMP_SLOTS) break;
        if (l.scatter === false || !((l.intensity ?? 1) > 0) || V.len(V.sub(l.pos, eye)) < 1.0) continue;
        slotOf.set(l, slotOf.size);
      }
      lights.sorted.forEach((l, i) => { lights.ext[i * 4] = slotOf.has(l) ? slotOf.get(l) : -1; });
      return slotOf;
    };

    // cheap content signatures (FNV-1a over quantised numbers) for the depth
    // map caches: boxes within reach of a point (or all), and posed meshes
    const fnv = (h, x) => Math.imul(h ^ (Math.round(x * 256) | 0), 16777619) >>> 0;
    const boxSig = (list, at, reach) => {
      let h = 2166136261;
      for (const b of list) {
        if (at) {
          const r = reach + 1.733 * Math.max(b.e[0], b.e[1], b.e[2]);
          const dx = b.c[0] - at[0], dy = b.c[1] - at[1], dz = b.c[2] - at[2];
          if (dx * dx + dy * dy + dz * dz > r * r) continue;
        }
        for (let k = 0; k < 3; k++) { h = fnv(h, b.c[k]); h = fnv(h, b.e[k]); }
        h = fnv(h, b.yaw || 0); h = fnv(h, b.emissive > 0 ? 1 : 0);
      }
      return h;
    };
    const itemSig = (list, rows) => {
      let h = 2166136261;
      for (const it of list) {
        for (let k = 0; k < 16; k++) h = fnv(h, it.matrix[k] * 64);
        const skin = it.row >= 0 ? rows[it.row] : null;
        if (skin) for (let k = 0; k < skin.length; k += 7) h = fnv(h, skin[k] * 64);
      }
      return h;
    };

    const uploadBones = (rows) => {
      if (rows.length > boneRows) {
        while (boneRows < rows.length) boneRows *= 2;
        gl.deleteTexture(boneTex);
        boneTex = tex2d(4 * 128, boneRows, gl.RGBA32F, gl.RGBA, gl.FLOAT, gl.NEAREST);
        boneData = new Float32Array(4 * 128 * boneRows * 4);
      }
      boneData.fill(0);
      rows.forEach((skin, r) => boneData.set(skin.subarray(0, Math.min(skin.length, 128 * 16)), r * 4 * 128 * 4));
      gl.bindTexture(gl.TEXTURE_2D, boneTex);
      gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 4 * 128, boneRows, gl.RGBA, gl.FLOAT, boneData);
      gl.bindTexture(gl.TEXTURE_2D, null);
    };

    // character instance -> model matrix
    const charModel = (c, m, bob) => {
      const s = (c.scale || 1) * (m.fit || 1);
      let mm = M.trs([c.pos[0], c.pos[1] + (bob || 0), c.pos[2]], [0, Math.sin((c.yaw || 0) / 2), 0, Math.cos((c.yaw || 0) / 2)], [s, s, s]);
      if (c.dead) mm = M.mul(mm, M.mul(M.trs([0, 0.20, 0.88], [0, 0, 0, 1], [1, 1, 1]), M.rotAxis([1, 0, 0], -Math.PI / 2)));
      return mm;
    };

    const drawMeshes = (prog, depthOnly, items, rows, extra) => {
      gl.useProgram(prog);
      // generic values for arrays a primitive does not have (global GL state, so
      // set here rather than per VAO; the integer joint slot must stay integer)
      gl.vertexAttrib4f(3, 1, 0, 0, 1); gl.vertexAttribI4ui(4, 0, 0, 0, 0); gl.vertexAttrib4f(5, 1, 0, 0, 0);
      gl.activeTexture(gl.TEXTURE7); gl.bindTexture(gl.TEXTURE_2D, boneTex); gl.uniform1i(prog.u("uBones"), 7);
      items.forEach((it) => {
        const m = R.models[it.model];
        if (!m) return;
        const row = it.row ?? -1;
        gl.uniform1i(prog.u("uBoneRow"), Math.max(0, row));
        for (const d of m.draws) {
          const model = M.mul(it.matrix, d.node);
          gl.uniformMatrix4fv(prog.u("uModel"), false, model);
          gl.uniform1i(prog.u("uSkinned"), R.toggles.skinning !== false && d.skinned && row >= 0 ? 1 : 0);
          if (!depthOnly) {
            const mt = d.mat;
            gl.activeTexture(gl.TEXTURE4); gl.bindTexture(gl.TEXTURE_2D, mt.base()); gl.uniform1i(prog.u("uBaseTex"), 4);
            gl.activeTexture(gl.TEXTURE5); gl.bindTexture(gl.TEXTURE_2D, mt.normal()); gl.uniform1i(prog.u("uNormalTex"), 5);
            gl.activeTexture(gl.TEXTURE6); gl.bindTexture(gl.TEXTURE_2D, mt.mr()); gl.uniform1i(prog.u("uMrTex"), 6);
            gl.activeTexture(gl.TEXTURE8); gl.bindTexture(gl.TEXTURE_2D, mt.em()); gl.uniform1i(prog.u("uEmTex"), 8);
            gl.uniform3fv(prog.u("uTint"), it.tint ? [mt.tint[0] * it.tint[0], mt.tint[1] * it.tint[1], mt.tint[2] * it.tint[2]] : mt.tint);
            gl.uniform3fv(prog.u("uEmissive"), it.emissive || mt.emissive);
            gl.uniform1f(prog.u("uRoughF"), mt.roughF); gl.uniform1f(prog.u("uMetalF"), mt.metalF);
            gl.uniform1f(prog.u("uAlphaCut"), mt.alphaCut);
            gl.uniform1f(prog.u("uUseNormal"), R.toggles.normalMaps && mt.hasNormal ? 1 : 0);
            gl.uniform1i(prog.u("uHasTangent"), d.hasTangent ? 1 : 0);
            gl.uniform1f(prog.u("uHit"), it.hit || 0);
          } else {
            // alpha-masked materials cut their holes in the depth passes too
            const mt = d.mat;
            if (mt.alphaCut > 0) { gl.activeTexture(gl.TEXTURE4); gl.bindTexture(gl.TEXTURE_2D, mt.base()); }
            gl.uniform1i(prog.u("uBaseTex"), 4);
            gl.uniform1f(prog.u("uAlphaCut"), mt.alphaCut);
            if (extra) extra(prog);
          }
          gl.bindVertexArray(d.vao);
          gl.drawElements(gl.TRIANGLES, d.count, d.type, 0);
          R.stats.draws++; R.stats.tris += d.count / 3;
        }
      });
    };

    // a carried rifle built from boxes at the posed right hand (the boxes ride in
    // the world instance list, so they cast shadows and take SSAO like the rest)
    const weaponBoxes = (c, m) => {
      const sk = m && m.skeleton;
      if (!sk || !c._glob || c.dead || !c.weapon) return [];
      const j = sk.byName.get("RHand");
      if (j === undefined) return [];
      const hand = M.apply(c._matrix, M.apply(c._glob[j], [0, 0, 0]));
      const yaw = c.yaw || 0, fx = Math.sin(yaw), fz = Math.cos(yaw);
      const at = (fwd, up) => [hand[0] + fx * fwd, hand[1] + up, hand[2] + fz * fwd];
      // finishes, not raw metal: a parkerized / anodized receiver, barrel and
      // optic are dielectric coatings (metalness 0, linear albedo ~0.05); a
      // part-metal dark steel had an F0 of ~0.08 and rendered black
      const coat = [0.25, 0.25, 0.26, 1], poly = [0.20, 0.20, 0.19, 1];
      const part = (fwd, up, e, col, rough, metal) => ({ c: at(fwd, up), e, yaw, col, matId: 3, emissive: 0, rough, metal, uv: 1, flags: 0, hash: 39 });
      return [
        part(0.10, 0.05, [0.028, 0.045, 0.21], coat, 0.5, 0.0),           // receiver + handguard
        part(0.43, 0.06, [0.011, 0.011, 0.15], coat, 0.45, 0.0),          // barrel
        part(0.08, -0.04, [0.018, 0.065, 0.032], poly, 0.65, 0.0),        // magazine
        part(-0.17, 0.02, [0.024, 0.05, 0.10], poly, 0.7, 0.0),           // stock
        part(0.06, 0.11, [0.012, 0.022, 0.05], coat, 0.4, 0.0),           // optic
      ];
    };

    // ---- the frame -----------------------------------------------------
    //  f: { width, height (internal), outWidth, outHeight (canvas), view, proj,
    //       eye, time, boxes: { vao, indexCount, upload(list), list }, characters,
    //       props, lights, lines, screens: [{ list, tex }], viewmodel: { list,
    //       proj, flash }, rain, grade, exposure, venom }
    R.render = (f) => {
      const w = Math.max(2, f.width | 0), h = Math.max(2, f.height | 0);
      const ow = f.outWidth || w, oh = f.outHeight || h;
      resize(w, h);
      R.stats = { draws: 0, tris: 0, lights: 0, characters: 0, models: {}, passes: [], size: [w, h], out: [ow, oh] };
      const time = f.time || 0;
      const lights = packLights(f.lights || [], f.eye);
      const slotOf = lampSlots(lights, f.eye);
      R.stats.lights = lights.n;
      const invView = M.invert(f.view);

      // characters: pose + bone rows
      const items = [], rows = [], extra = [];
      if (R.toggles.characters) {
        for (const c of (f.characters || [])) {                   // one bone row each
          const m = R.models[c.model];
          if (!m) continue;
          let bob = 0, skin = null;
          if (m.skeleton) {
            const res = poseSkeleton(m.skeleton, c.dead ? Object.assign({}, c.anim || {}, { state: "dead" }) : (c.anim || {}),
                                     { skin: new Float32Array(m.skeleton.n * 16) });
            skin = res.skin; bob = c.dead ? 0 : (res.bob || 0) * (m.fit || 1);
            c._glob = res.glob;
          }
          const matrix = charModel(c, m, bob);
          c._matrix = matrix;
          items.push({ model: c.model, matrix, tint: c.tint, hit: c.hit, emissive: c.emissive, row: skin ? rows.length : -1 });
          R.stats.models[c.model] = (R.stats.models[c.model] || 0) + 1;
          if (skin) rows.push(skin);
          for (const b of weaponBoxes(c, m)) extra.push(b);
        }
      }
      for (const p of (f.props || [])) {
        const m = R.models[p.model];
        if (!m) continue;
        const s = (p.scale || 1) * (m.fit || 1);
        items.push({ model: p.model, matrix: M.trs(p.pos, [0, Math.sin((p.yaw || 0) / 2), 0, Math.cos((p.yaw || 0) / 2)], [s, s, s]),
                     emissive: p.emissive, row: -1 });
      }
      // a bounding sphere per item, for the lamp passes
      for (const it of items) {
        const m = R.models[it.model], mm = it.matrix;
        it.centre = M.apply(mm, [(m.bmin[0] + m.bmax[0]) / 2, (m.bmin[1] + m.bmax[1]) / 2, (m.bmin[2] + m.bmax[2]) / 2]);
        it.radius = 0.5 * V.len(V.sub(m.bmax, m.bmin)) * Math.hypot(mm[0], mm[1], mm[2]);
      }
      R.stats.characters = rows.length;
      if (rows.length) uploadBones(rows);

      // Boxes with alpha < 1 (smoke, optical camo, blood pools, light pools) are
      // translucent: they stay out of every depth pass and are blended after
      // the opaque meshes. The opaque ones are uploaded now and drawn by the
      // shadow, lamp, cover, pre-pass and main passes.
      const all = f.boxes ? (extra.length ? f.boxes.list.concat(extra) : f.boxes.list) : [];
      const world = [], glassy = [];
      for (const b of all) (b.col && b.col[3] !== undefined && b.col[3] < 0.999 ? glassy : world).push(b);
      const boxN = f.boxes && world.length ? f.boxes.upload(world) : 0;
      const idxN = (f.boxes && f.boxes.indexCount) || 36;
      const drawBoxes = () => {
        if (!boxN) return;
        gl.bindVertexArray(f.boxes.vao);
        gl.drawElementsInstanced(gl.TRIANGLES, idxN, gl.UNSIGNED_SHORT, 0, boxN);
        R.stats.draws++; R.stats.tris += boxN * 12;
      };
      const drawList = (list) => {
        const n = f.boxes.upload(list);
        if (!n) return;
        gl.bindVertexArray(f.boxes.vao);
        gl.drawElementsInstanced(gl.TRIANGLES, idxN, gl.UNSIGNED_SHORT, 0, n);
        R.stats.draws++; R.stats.tris += n * 12;
      };
      const depthCam = (p, view, proj, cull, minSize) => {
        gl.uniformMatrix4fv(p.u("uView"), false, view); gl.uniformMatrix4fv(p.u("uProj"), false, proj);
        if (cull !== undefined) gl.uniform1f(p.u("uCullEmit"), cull);
        if (cull !== undefined) gl.uniform1f(p.u("uMinSize"), minSize || 0);
      };
      const worldSig = boxSig(world, null, 0), itemsSig = itemSig(items, rows) ^ (R.toggles.skinning ? 0 : 0x5a5a5a5a);

      // 1. shadow map (moon key)
      unbindAll();
      gl.enable(gl.DEPTH_TEST); gl.depthMask(true); gl.disable(gl.BLEND); gl.disable(gl.CULL_FACE);
      const sd = V.norm(R.look.sunDir), up = Math.abs(sd[1]) > 0.95 ? [0, 0, 1] : [0, 1, 0];
      // centred 12 m ahead of the eye, where the view is, and moved in whole
      // shadow texels (light-space x/y) so static edges do not crawl
      const vf = [-f.view[2], 0, -f.view[10]], vfl = Math.hypot(vf[0], vf[2]) || 1;
      const lv0 = M.lookAt(V.scale(sd, -40), [0, 0, 0], up), stx = 68 / SHADOW;
      const ls = M.apply(lv0, f.shadowCentre || [f.eye[0] + vf[0] / vfl * 12, 0, f.eye[2] + vf[2] / vfl * 12]);
      ls[0] = Math.round(ls[0] / stx) * stx; ls[1] = Math.round(ls[1] / stx) * stx;
      const centre = M.apply(M.invert(lv0), ls);
      const lv = M.lookAt(V.sub(centre, V.scale(sd, 40)), centre, up);
      const lp = M.ortho(-34, 34, -34, 34, 1, 90);
      const shadowVP = M.mul(lp, lv);
      f.shadowVP = shadowVP;
      // 0.0005 of the 89 m depth range is 4.5 cm; the normal offset does the rest
      frame.shadowBias = 0.0005;
      if (R.toggles.shadows) {
        const key = `${Array.from(shadowVP, (x) => x.toFixed(5)).join(",")}|${worldSig}|${itemsSig}`;
        if (key !== depthCache.moon) {
          depthCache.moon = key;
          gl.bindFramebuffer(gl.FRAMEBUFFER, shadowF.fb);
          gl.viewport(0, 0, SHADOW, SHADOW);
          gl.clear(gl.DEPTH_BUFFER_BIT);
          gl.useProgram(P.boxDepth);
          depthCam(P.boxDepth, lv, lp, 1, 0);
          drawBoxes();
          drawMeshes(P.meshDepth, true, items, rows, (p) => depthCam(p, lv, lp));
        }
      }
      R.stats.passes.push("shadow");

      // 1b. lamp shadows: six 90-degree depth tiles per atlas slot, redrawn only
      // when the lamp, the boxes within its range or the meshes near it change
      if (slotOf.size) {
        const FACES = [[[1, 0, 0], [0, 1, 0]], [[-1, 0, 0], [0, 1, 0]], [[0, 1, 0], [0, 0, 1]],
                       [[0, -1, 0], [0, 0, 1]], [[0, 0, 1], [0, 1, 0]], [[0, 0, -1], [0, 1, 0]]];
        unbindAll();
        gl.bindFramebuffer(gl.FRAMEBUFFER, lampF.fb);
        gl.enable(gl.SCISSOR_TEST);
        let drawn = 0;
        for (const [l, slot] of slotOf) {
          const lpos = l.pos, far = l.range || 12;
          // meshes in reach; a lamp inside a mesh's bounds is that mesh's own
          // lamp (the lantern prop round its mantle) and must not black it out
          const near = items.filter((it) => {
            const d = V.len(V.sub(it.centre, lpos));
            return d < far + it.radius && d > it.radius + 0.05;
          });
          const key = `${lpos.map((x) => x.toFixed(3)).join(",")}|${far}|${boxSig(world, lpos, far)}|` +
                      `${itemSig(near, rows) ^ (R.toggles.skinning ? 0 : 0x5a5a5a5a)}`;
          if (key === depthCache.lamp[slot]) continue;
          depthCache.lamp[slot] = key;
          drawn++;
          // perspective, 90 degrees plus the guard band, depth near..far
          const proj = new Float32Array(16);
          proj[0] = proj[5] = 1 / LAMP_GUARD;
          proj[10] = -(far + LAMP_NEAR) / (far - LAMP_NEAR); proj[11] = -1; proj[14] = -2 * far * LAMP_NEAR / (far - LAMP_NEAR);
          gl.viewport(0, slot * LAMP_TILE, 6 * LAMP_TILE, LAMP_TILE);
          gl.scissor(0, slot * LAMP_TILE, 6 * LAMP_TILE, LAMP_TILE);
          gl.clear(gl.DEPTH_BUFFER_BIT);
          for (let face = 0; face < 6; face++) {
            const [ax, upv] = FACES[face];
            gl.viewport(face * LAMP_TILE, slot * LAMP_TILE, LAMP_TILE, LAMP_TILE);
            gl.scissor(face * LAMP_TILE, slot * LAMP_TILE, LAMP_TILE, LAMP_TILE);
            const view = M.lookAt(lpos, V.add(lpos, ax), upv);
            gl.useProgram(P.boxDepth);
            depthCam(P.boxDepth, view, proj, 1, 0);
            drawBoxes();
            // meshes whose bounding sphere reaches this face's frustum
            const xa = V.cross(upv, V.scale(ax, -1)), ya = V.cross(V.scale(ax, -1), xa);
            const inFace = near.filter((it) => {
              const d = V.sub(it.centre, lpos), z = V.dot(d, ax), r = it.radius * 1.42;
              return z > -it.radius && Math.abs(V.dot(d, xa)) < z * LAMP_GUARD + r && Math.abs(V.dot(d, ya)) < z * LAMP_GUARD + r;
            });
            if (inFace.length) drawMeshes(P.meshDepth, true, inFace, rows, (p) => depthCam(p, view, proj));
          }
        }
        gl.disable(gl.SCISSOR_TEST);
        R.stats.passes.push(drawn ? "lampShadow" : "lampShadow(cached)");
      }

      // 1c. overhead cover: the opaque boxes seen from straight above (guns and
      // debris skipped), for rain, wetness and sky light under roofs
      {
        const cx = Math.round(f.eye[0] / 8) * 8, cz = Math.round(f.eye[2] / 8) * 8, hw = COVER_EXT / 2;
        const cview = M.lookAt([cx, COVER_TOP, cz], [cx, 0, cz], [0, 0, 1]);
        const cproj = M.ortho(-hw, hw, -hw, hw, COVER_NEAR, COVER_FAR);
        frame.coverVP = M.mul(cproj, cview);
        const key = `${cx},${cz}|${worldSig}`;
        if (R.toggles.cover && key !== depthCache.cover) {
          depthCache.cover = key;
          unbindAll();
          gl.bindFramebuffer(gl.FRAMEBUFFER, coverF.fb);
          gl.viewport(0, 0, COVER_RES, COVER_RES);
          gl.clear(gl.DEPTH_BUFFER_BIT);
          gl.useProgram(P.boxDepth);
          depthCam(P.boxDepth, cview, cproj, 0, 0.3);
          drawBoxes();
          R.stats.passes.push("cover");
        }
      }

      // 2. depth pre-pass + SSAO
      const vp = M.mul(f.proj, f.view);
      unbindAll();
      gl.bindFramebuffer(gl.FRAMEBUFFER, tg.pre.fb);
      gl.viewport(0, 0, W, H);
      gl.clear(gl.DEPTH_BUFFER_BIT);
      gl.enable(gl.CULL_FACE); gl.cullFace(gl.BACK);
      gl.useProgram(P.boxDepth);
      depthCam(P.boxDepth, f.view, f.proj, 0, 0);
      drawBoxes();
      gl.disable(gl.CULL_FACE);
      drawMeshes(P.meshDepth, true, items, rows, (p) => depthCam(p, f.view, f.proj));
      gl.disable(gl.DEPTH_TEST);
      if (R.toggles.ssao) {
        unbindAll();
        gl.bindFramebuffer(gl.FRAMEBUFFER, tg.aoF.fb);
        gl.viewport(0, 0, tg.hw, tg.hh);
        gl.useProgram(P.ssao);
        gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, tg.depth); gl.uniform1i(P.ssao.u("uDepth"), 0);
        gl.uniformMatrix4fv(P.ssao.u("uInvProj"), false, M.invert(f.proj));
        gl.uniformMatrix4fv(P.ssao.u("uProj"), false, f.proj);
        gl.uniform1f(P.ssao.u("uRadius"), 0.55);
        gl.uniform1f(P.ssao.u("uTime"), time);
        fsDraw();
        unbindAll();
        gl.bindFramebuffer(gl.FRAMEBUFFER, tg.ao2F.fb);
        gl.useProgram(P.blurAo);
        gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, tg.ao); gl.uniform1i(P.blurAo.u("uSrc"), 0);
        gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, tg.depth); gl.uniform1i(P.blurAo.u("uDepth"), 1);
        gl.uniform2f(P.blurAo.u("uTexel"), 1 / tg.hw, 1 / tg.hh);
        fsDraw();
        // the blurred result lives in ao2: swap so lighting samples tg.ao
        const t = tg.ao; tg.ao = tg.ao2; tg.ao2 = t; const ff = tg.aoF; tg.aoF = tg.ao2F; tg.ao2F = ff;
        R.stats.passes.push("ssao");
      }

      // 3. main HDR pass
      unbindAll();
      gl.bindFramebuffer(gl.FRAMEBUFFER, tg.main.fb);
      gl.viewport(0, 0, W, H);
      gl.clearColor(0, 0, 0, 1);
      gl.clear(gl.COLOR_BUFFER_BIT);                        // depth: kept from the pre-pass
      gl.disable(gl.DEPTH_TEST);
      gl.useProgram(P.sky);
      gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, envTex); gl.uniform1i(P.sky.u("uEnvSpec"), 0);
      gl.uniformMatrix4fv(P.sky.u("uInvViewProj"), false, M.invert(vp));
      gl.uniform3fv(P.sky.u("uIblTint"), R.look.iblTint);
      gl.uniform1f(P.sky.u("uIblScale"), iblNow());
      gl.uniform1f(P.sky.u("uSkyLod"), 0.0);
      setScatter(P.sky, f, lights);
      fsDraw();
      gl.enable(gl.DEPTH_TEST); gl.depthMask(true); gl.depthFunc(gl.LEQUAL);
      gl.enable(gl.CULL_FACE); gl.cullFace(gl.BACK);
      gl.useProgram(P.box);
      setLighting(P.box, f, lights);
      gl.activeTexture(gl.TEXTURE8); gl.bindTexture(gl.TEXTURE_2D, T.white); gl.uniform1i(P.box.u("uScreen"), 8);
      gl.activeTexture(gl.TEXTURE9); gl.bindTexture(gl.TEXTURE_2D, T.detail); gl.uniform1i(P.box.u("uDetailTex"), 9);
      gl.uniformMatrix4fv(P.box.u("uView"), false, f.view);
      gl.uniformMatrix4fv(P.box.u("uProj"), false, f.proj);
      gl.uniformMatrix4fv(P.box.u("uToWorld"), false, M.ident());
      gl.uniform1f(P.box.u("uTime"), time);
      gl.uniform1f(P.box.u("uDetail"), R.toggles.detail ? 1 : 0);
      gl.uniform1f(P.box.u("uUnlit"), 0);
      drawBoxes();
      for (const sc of (f.screens || [])) {                 // in-world monitors fed by RTT
        gl.activeTexture(gl.TEXTURE8); gl.bindTexture(gl.TEXTURE_2D, sc.tex || T.white);
        drawList(sc.list);
      }
      gl.activeTexture(gl.TEXTURE8); gl.bindTexture(gl.TEXTURE_2D, T.white);
      gl.disable(gl.CULL_FACE);
      gl.useProgram(P.mesh);
      setLighting(P.mesh, f, lights);
      gl.uniformMatrix4fv(P.mesh.u("uView"), false, f.view);
      gl.uniformMatrix4fv(P.mesh.u("uProj"), false, f.proj);
      drawMeshes(P.mesh, false, items, rows);
      // translucent boxes, premultiplied (the box shader writes col * a, a):
      // sorted far to near, depth-tested against the opaque frame but not
      // written; each box's inner faces first, then its outer faces, box by
      // box (two batched draws would put every back face under every front
      // face and lose the sort). Past the nearest 64, the far ones go in one
      // batch first: they sit under everything nearer anyway.
      if (glassy.length) {
        const e = f.eye, d2 = (b) => (b.c[0] - e[0]) ** 2 + (b.c[1] - e[1]) ** 2 + (b.c[2] - e[2]) ** 2;
        const sorted = glassy.map((b) => [d2(b), b]).sort((p, q) => q[0] - p[0]).map((x) => x[1]);
        gl.useProgram(P.box);
        gl.activeTexture(gl.TEXTURE8); gl.bindTexture(gl.TEXTURE_2D, T.white);
        gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA); gl.depthMask(false);
        gl.enable(gl.CULL_FACE);
        const drawBoth = (list) => {
          const n = f.boxes.upload(list);
          gl.bindVertexArray(f.boxes.vao);
          for (const face of [gl.FRONT, gl.BACK]) {
            gl.cullFace(face);
            gl.drawElementsInstanced(gl.TRIANGLES, idxN, gl.UNSIGNED_SHORT, 0, n);
            R.stats.draws++; R.stats.tris += n * 12;
          }
        };
        const split = Math.max(0, sorted.length - 64);
        if (split > 0) drawBoth(sorted.slice(0, split));
        for (let i = split; i < sorted.length; i++) drawBoth([sorted[i]]);
        gl.cullFace(gl.BACK); gl.disable(gl.CULL_FACE);
        gl.depthMask(true); gl.disable(gl.BLEND);
        R.stats.passes.push("translucent");
      }
      // tracers (additive light streaks)
      if (f.lines && f.lines.length) {
        const nl = Math.min(f.lines.length, 2048);
        const arr = new Float32Array(nl * 12);
        f.lines.slice(0, nl).forEach((l, i) => {
          const k = l.intensity || 6, c = [l.color[0] * k, l.color[1] * k, l.color[2] * k];
          arr.set([l.a[0], l.a[1], l.a[2], c[0], c[1], c[2], l.b[0], l.b[1], l.b[2], c[0], c[1], c[2]], i * 12);
        });
        gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE); gl.depthMask(false);
        gl.useProgram(P.line);
        gl.uniformMatrix4fv(P.line.u("uView"), false, f.view);
        gl.uniformMatrix4fv(P.line.u("uProj"), false, f.proj);
        gl.bindVertexArray(lineVao);
        gl.bindBuffer(gl.ARRAY_BUFFER, lineVbo);
        gl.bufferSubData(gl.ARRAY_BUFFER, 0, arr);
        gl.drawArrays(gl.LINES, 0, nl * 2);
        R.stats.draws++;
        gl.depthMask(true); gl.disable(gl.BLEND);
      }
      // rain
      const rainAmt = f.rain ?? 1;
      if (R.toggles.rain && rainAmt > 0) {
        const L = R.look;
        gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE); gl.depthMask(false);
        gl.useProgram(P.rain);
        gl.uniformMatrix4fv(P.rain.u("uView"), false, f.view);
        gl.uniformMatrix4fv(P.rain.u("uProj"), false, f.proj);
        setScatter(P.rain, f, lights);
        setCover(P.rain);
        gl.uniform3fv(P.rain.u("uWind"), [0.9, 0, 0.4]);
        gl.uniform1f(P.rain.u("uTime"), time);
        gl.uniform1f(P.rain.u("uSpeed"), L.rainSpeed);
        gl.uniform1f(P.rain.u("uLen"), L.rainSpeed * L.rainShutter);
        gl.uniform1f(P.rain.u("uRadius"), L.rainDrop * 0.5);
        gl.uniform1f(P.rain.u("uPixel"), 2 / (Math.abs(f.proj[5]) * H));   // metres per pixel at 1 m
        gl.uniform3fv(P.rain.u("uSH[0]"), envSH);
        gl.uniform3fv(P.rain.u("uIblTint"), L.iblTint);
        gl.uniform1f(P.rain.u("uIblScale"), iblNow());
        gl.uniform1f(P.rain.u("uRainLight"), L.rainLight * rainAmt);
        gl.bindVertexArray(rainVao);
        gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, Math.max(1, Math.round(L.rainCount * rainAmt)));
        R.stats.draws++;
        gl.depthMask(true); gl.disable(gl.BLEND);
        R.stats.passes.push("rain");
      }
      // 3b. cinematic depth of field: blur the world (sky + geometry + rain,
      // not the viewmodel) by per-pixel CoC, writing the blurred frame into
      // the DOF target. The viewmodel is drawn on top afterwards, crisp.
      const dofOn = !!(R.toggles.dof && R.look.dof > 0.01);
      if (dofOn) {
        unbindAll();
        gl.bindFramebuffer(gl.FRAMEBUFFER, tg.dofF.fb);
        gl.viewport(0, 0, W, H);
        gl.clearColor(0, 0, 0, 1);
        gl.clear(gl.COLOR_BUFFER_BIT);
        gl.useProgram(P.dof);
        gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, tg.hdr); gl.uniform1i(P.dof.u("uSrc"), 0);
        gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, tg.depth); gl.uniform1i(P.dof.u("uDepth"), 1);
        gl.uniform2f(P.dof.u("uTexel"), 1 / W, 1 / H);
        gl.uniform1f(P.dof.u("uFocus"), Math.max(0.2, R.look.dofFocus || 2.5));
        gl.uniform1f(P.dof.u("uBlur"), R.look.dofBlur * R.look.dof);
        gl.uniform1f(P.dof.u("uNear"), f.near != null ? f.near : 0.05);
        gl.uniform1f(P.dof.u("uFar"), f.far != null ? f.far : 120);
        fsDraw();
        R.stats.passes.push("dof");
      }

      // first-person weapons: view-space boxes, lit in world space
      const vm = f.viewmodel;
      if (vm && ((vm.list && vm.list.length) || (vm.flash && vm.flash.length))) {
        gl.clear(gl.DEPTH_BUFFER_BIT);
        gl.useProgram(P.box);
        gl.activeTexture(gl.TEXTURE8); gl.bindTexture(gl.TEXTURE_2D, T.white);
        gl.uniformMatrix4fv(P.box.u("uView"), false, M.ident());
        gl.uniformMatrix4fv(P.box.u("uProj"), false, vm.proj);
        gl.uniformMatrix4fv(P.box.u("uToWorld"), false, invView);
        gl.uniform1f(P.box.u("uDetail"), 1);
        gl.uniform1f(P.box.u("uUseAO"), 0);
        // the visor lamp sits a hand's width behind the guns: leave spots out of
        // the weapon lighting or it blows the receivers out to white. Lamps keep
        // their atlas slots, so a lamp behind a wall does not light the guns.
        const vmL = packLights((f.lights || []).filter((l) => l.type !== "spot"), f.eye, slotOf);
        gl.uniform4fv(P.box.u("uLightPos[0]"), vmL.pos);
        gl.uniform4fv(P.box.u("uLightCol[0]"), vmL.col);
        gl.uniform4fv(P.box.u("uLightDir[0]"), vmL.dir);
        gl.uniform4fv(P.box.u("uLightExt[0]"), vmL.ext);
        gl.uniform1i(P.box.u("uLightCount"), vmL.n);
        if (vm.list && vm.list.length) {
          gl.enable(gl.CULL_FACE);
          drawList(vm.list);
          gl.disable(gl.CULL_FACE);
        }
        if (vm.flash && vm.flash.length) {          // self-lit, not occluded by its own barrel
          gl.uniform1f(P.box.u("uUnlit"), 1);
          gl.disable(gl.DEPTH_TEST);
          drawList(vm.flash);
          gl.enable(gl.DEPTH_TEST);
          gl.uniform1f(P.box.u("uUnlit"), 0);
        }
        R.stats.passes.push("viewmodel");
      }
      gl.disable(gl.DEPTH_TEST); gl.depthFunc(gl.LESS);
      R.stats.passes.push("hdr");

      // exposure: HDR units x unitNits = cd/m^2, and the saturation-based
      // exposure for EV100 maps 1.2 x 2^EV100 cd/m^2 to 1.0
      const L = R.look;
      const exposure = (L.unitNits / (1.2 * Math.pow(2, L.ev100))) * L.exposure * (f.exposure || 1);

      // 4. bloom
      if (R.toggles.bloom) {
        const B = tg.bloom;
        const frameTex = dofOn ? tg.dof : tg.hdr;
        unbindAll();
        gl.bindFramebuffer(gl.FRAMEBUFFER, B[0].f.fb);
        gl.viewport(0, 0, B[0].w, B[0].h);
        gl.useProgram(P.bright);
        gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, frameTex); gl.uniform1i(P.bright.u("uSrc"), 0);
        gl.uniform2f(P.bright.u("uTexel"), 1 / W, 1 / H);
        gl.uniform1f(P.bright.u("uThreshold"), L.threshold);
        gl.uniform1f(P.bright.u("uExposure"), exposure);
        fsDraw();
        gl.useProgram(P.down);
        for (let i = 1; i < B.length; i++) {
          unbindAll();
          gl.bindFramebuffer(gl.FRAMEBUFFER, B[i].f.fb);
          gl.viewport(0, 0, B[i].w, B[i].h);
          gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, B[i - 1].t); gl.uniform1i(P.down.u("uSrc"), 0);
          gl.uniform2f(P.down.u("uTexel"), 1 / B[i - 1].w, 1 / B[i - 1].h);
          fsDraw();
        }
        gl.useProgram(P.bloom);
        // gaussian-weighted upsample, additive: each mip is blurred (not just
        // box-averaged) and ADDED to the previous (coarser) mip, so the glow
        // reads as a soft luminous halo, not a wash
        gl.enable(gl.BLEND); gl.blendFunc(gl.ONE, gl.ONE);
        for (let i = B.length - 1; i > 0; i--) {
          unbindAll();
          gl.bindFramebuffer(gl.FRAMEBUFFER, B[i - 1].f.fb);
          gl.viewport(0, 0, B[i - 1].w, B[i - 1].h);
          gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, B[i].t); gl.uniform1i(P.bloom.u("uSrc"), 0);
          gl.uniform2f(P.bloom.u("uTexel"), 1 / B[i].w, 1 / B[i].h);
          gl.uniform1f(P.bloom.u("uRadius"), 1.4 * i);
          fsDraw();
        }
        gl.disable(gl.BLEND);
        R.stats.passes.push("bloom");
      }

      // 5. tone map + grade -> LDR, then edge AA (and the upscale) -> canvas
      unbindAll();
      gl.bindFramebuffer(gl.FRAMEBUFFER, tg.ldrF.fb);
      gl.viewport(0, 0, W, H);
      gl.useProgram(P.composite);
      const frameTex = dofOn ? tg.dof : tg.hdr;
      gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, frameTex); gl.uniform1i(P.composite.u("uHdr"), 0);
      gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D, tg.bloom[0].t); gl.uniform1i(P.composite.u("uBloom"), 1);
      const gr = R.toggles.grade;
      gl.uniform3fv(P.composite.u("uGrade"), f.grade || [1, 1, 1]);
      gl.uniform3fv(P.composite.u("uLift"), gr ? L.lift : [0, 0, 0]);
      gl.uniform3fv(P.composite.u("uGain"), gr ? L.gain : [1, 1, 1]);
      gl.uniform1f(P.composite.u("uExposure"), exposure);
      gl.uniform1f(P.composite.u("uBloomK"), R.toggles.bloom ? L.bloom : 0);
      gl.uniform1f(P.composite.u("uTime"), f.grainTime ?? time);
      gl.uniform1f(P.composite.u("uVignette"), gr ? L.vignette : 0);
      gl.uniform1f(P.composite.u("uGrain"), gr ? L.grain : 0);
      gl.uniform1f(P.composite.u("uAberration"), gr ? L.aberration * (f.venom ? 4 : 1) : 0);
      gl.uniform1f(P.composite.u("uSaturation"), gr ? L.saturation : 1);
      gl.uniform1f(P.composite.u("uDistort"), R.toggles.lens ? (L.distortion || 0) : 0);
      fsDraw();
      unbindAll();
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      gl.viewport(0, 0, ow, oh);
      gl.useProgram(P.fxaa);
      gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D, tg.ldr); gl.uniform1i(P.fxaa.u("uSrc"), 0);
      gl.uniform2f(P.fxaa.u("uTexel"), 1 / W, 1 / H);
      gl.uniform1f(P.fxaa.u("uOn"), R.toggles.fxaa ? 1 : 0);
      fsDraw();
      unbindAll();
      gl.bindVertexArray(null);
      gl.enable(gl.DEPTH_TEST);
      R.stats.passes.push("post");
      return R.stats;
    };

    R.ok = true;
    return R;
  }

  return { create, parseGlb, decodeHdr, shFromEquirect, buildSkeleton, poseSkeleton, M, V, b64 };
})();
if (typeof window !== "undefined") window.GFRender = GFRender;
if (typeof module !== "undefined" && module.exports) module.exports = GFRender;
