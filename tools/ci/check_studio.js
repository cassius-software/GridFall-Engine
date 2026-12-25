#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_studio.js - GridEd Studio gate.
//
//  The previous version stubbed WebGL2 with a permissive catch-all, so it
//  happily passed a renderer that drew a pitch-black viewport on real hardware:
//  a DEPTH_COMPONENT24 shadow texture with LINEAR filtering is an *incomplete*
//  texture in WebGL2 (it samples as 0,0,0,1, so every fragment is shadowed),
//  and two RTT passes drew into framebuffers whose textures were still bound to
//  sampler units (a feedback loop that silently drops the draw).
//
//  Neither is visible to a mock that returns `true` for everything. So this gate
//  now keeps real GL state and checks it:
//
//    1. GL state law     - depth textures must be NEAREST, every framebuffer must
//                          be completeness-checked, no draw may sample a texture
//                          attached to the framebuffer it renders into, and the
//                          final pass must target the default FBO with a
//                          full-canvas viewport.
//    2. software render  - a CPU probe transforms every scene vertex through the
//                          real view*proj and requires vertices inside clip
//                          space, then ray-casts the scene and shades it with the
//                          fragment shader's own maths (sun/shadow/headlamp
//                          forced to zero) to prove no surface is black.
//    3. live gameplay    - PLAY LIVE is the default mode and the mechanics work:
//                          walking, stair climbing, jumping, dual-wield fire,
//                          wall destruction, Venom time dilation, vehicles,
//                          the interruptible radio call and the ATU deployment.
//    4. replay mode      - the trace scrubber still works.
//
//      node tools/ci/check_studio.js viewer/grided_studio.html
// ===========================================================================
"use strict";

const fs = require("fs");
const vm = require("vm");

const file = process.argv[2] || "viewer/grided_studio.html";
const html = fs.readFileSync(file, "utf8");

let failures = 0;
const fail = (msg) => { console.error(`FAIL ${msg}`); failures++; };
const pass = (msg) => console.log(`  ok   ${msg}`);

// ===========================================================================
//  1. stateful WebGL2 stub
// ===========================================================================
const E = {
  NONE: 0, DEPTH_COMPONENT: 6402, DEPTH_COMPONENT16: 33189, DEPTH_COMPONENT24: 33190,
  RGBA: 6408, RGBA8: 32856, UNSIGNED_BYTE: 5121, UNSIGNED_INT: 5125, FLOAT: 5126,
  TEXTURE_2D: 3553, FRAMEBUFFER: 36160, RENDERBUFFER: 36161,
  COLOR_ATTACHMENT0: 36064, DEPTH_ATTACHMENT: 36096,
  FRAMEBUFFER_COMPLETE: 36053, FRAMEBUFFER_INCOMPLETE_ATTACHMENT: 36054,
  TEXTURE_MIN_FILTER: 10241, TEXTURE_MAG_FILTER: 10240, TEXTURE_WRAP_S: 10242,
  TEXTURE_WRAP_T: 10243, TEXTURE_COMPARE_MODE: 34892, COMPARE_REF_TO_TEXTURE: 34894,
  NEAREST: 9728, LINEAR: 9729, CLAMP_TO_EDGE: 33071, REPEAT: 10497,
  TEXTURE0: 33984, ARRAY_BUFFER: 34962, ELEMENT_ARRAY_BUFFER: 34963,
  TRIANGLES: 4, LINES: 1, UNSIGNED_SHORT: 5123,
  VERTEX_SHADER: 35633, FRAGMENT_SHADER: 35632, COMPILE_STATUS: 35713, LINK_STATUS: 35714,
  DEPTH_TEST: 2929, CULL_FACE: 2884, BACK: 1029, FRONT: 1028,
  COLOR_BUFFER_BIT: 16384, DEPTH_BUFFER_BIT: 256, STATIC_DRAW: 35044, DYNAMIC_DRAW: 35048,
};
const DEPTH_FORMATS = new Set([E.DEPTH_COMPONENT16, E.DEPTH_COMPONENT24, E.DEPTH_COMPONENT]);

// TEXTUREn constants: without them every unit above 0 aliased one fake unit and a
// stale binding could hide behind (or be blamed on) any other.
for (let i = 1; i < 32; i++) E["TEXTURE" + i] = E.TEXTURE0 + i;

const G = {
  textures: new Map(),      // id -> {format, min, mag, compare, w, h}
  fbos: new Map(),          // id -> {color: texId|null, depthRB: bool, depthTex: texId|null, checked, status}
  binds: new Map(),         // unit -> texture id
  activeUnit: 0,
  program: null,            // the bound program (its vertex source drives law 2)
  boundFbo: null,
  viewport: [0, 0, 300, 150],
  canvas: { width: 1280, height: 720 },
  draws: [],
  subOverflow: [],          // texSubImage2D calls that did not fit their texture
  lastSub: null,
  uniforms: [],
  nan: 0,
  idc: 0,
  // VAO-scoped attribute state. WebGL2 (ES 3.0) keeps enable/pointer/divisor per
  // vertex array object; modelling this is the whole point, because the bug that
  // made every instanced box invisible was attribute setup landing on the
  // default VAO instead of the instanced one.
  vaos: new Map(),          // id -> {attrs: Map(loc -> {enabled, buffer, stride, offset, comps, divisor}), element: buffer|null}
  boundVao: 0,              // 0 = the default VAO
  vaoChecks: { instanced: 0, missing: [] },
};
function vaoLabel(v) { return v && typeof v === "object" ? `#${v.vao}` : String(v || 0); }
function vaoState(id) {
  const key = id || 0;
  if (!G.vaos.has(key)) G.vaos.set(key, { attrs: new Map(), element: null });
  return G.vaos.get(key);
}
vaoState(0);

const guard = (label, ...vals) => {
  for (const v of vals) if (typeof v === "number" && !Number.isFinite(v)) {
    G.nan++;
    if (G.nan < 4) console.error(`  NaN/Infinity reached GL: ${label} = ${v}`);
  }
};
const guardArr = (label, a) => {
  if (!a) return;
  for (let i = 0; i < a.length; i++) guard(`${label}[${i}]`, a[i]);
};

function attachedTextures(fb) {
  const f = G.fbos.get(fb);
  if (!f) return new Set();
  const s = new Set();
  if (f.color) s.add(f.color);
  if (f.depthTex) s.add(f.depthTex);
  return s;
}

const glStub = new Proxy({}, {
  get(_t, prop) {
    if (prop in E) return E[prop];
    if (typeof prop !== "string") return undefined;
    if (/^[A-Z0-9_]+$/.test(prop)) return 9000;
    switch (prop) {
      case "createShader": return (type) => ({ shader: true, type, src: "" });
      case "shaderSource": return (sh, src) => { if (sh) sh.src = String(src); };
      case "createProgram": return () => ({ program: true, vs: "" });
      case "attachShader": return (p, sh) => { if (p && sh && sh.type === E.VERTEX_SHADER) p.vs = sh.src; };
      case "useProgram": return (p) => { G.program = p || null; };
      // WS-8: float colour targets (the HDR path) are an extension in WebGL2
      case "getExtension": return (name) => (/^(EXT_color_buffer_float|OES_texture_float_linear)$/.test(name) ? { name } : null);
      case "createBuffer": return () => ({ buffer: ++G.idc });
      case "createVertexArray": return () => ({ vao: ++G.idc });
      case "createTexture": return () => { const id = ++G.idc; G.textures.set(id, { id, format: null, min: E.NEAREST, mag: E.NEAREST, compare: E.NONE }); return id; };
      case "createFramebuffer": return () => { const id = ++G.idc; G.fbos.set(id, { id, color: null, depthTex: null, depthRB: false, checked: 0, status: null }); return id; };
      case "createRenderbuffer": return () => ({ rb: ++G.idc });
      case "bindTexture": return (target, tex) => { G.binds.set(G.activeUnit, tex); };
      case "bindVertexArray": return (vao) => { G.boundVao = vao || 0; vaoState(G.boundVao); };
      case "enableVertexAttribArray": return (loc) => { vaoState(G.boundVao).attrs.set(loc, { ...(vaoState(G.boundVao).attrs.get(loc) || {}), enabled: true }); };
      case "disableVertexAttribArray": return (loc) => { const a = vaoState(G.boundVao).attrs.get(loc); if (a) a.enabled = false; };
      case "vertexAttribPointer": return (loc, comps, type, norm, stride, offset) => {
        const st = vaoState(G.boundVao);
        const prev = st.attrs.get(loc) || {};
        if (!prev.enabled) fail(`vertexAttribPointer(${loc}) without enableVertexAttribArray on VAO ${vaoLabel(G.boundVao)}`);
        st.attrs.set(loc, { ...prev, comps, stride, offset, buffer: G.binds.get("ARRAY"), type });
      };
      case "vertexAttribDivisor": return (loc, d) => {
        const a = vaoState(G.boundVao).attrs.get(loc);
        if (!a) fail(`vertexAttribDivisor(${loc}) before the attribute was enabled on VAO ${vaoLabel(G.boundVao)}`);
        else a.divisor = d;
      };
      case "bindBuffer": return (target, buf) => {
        if (target === E.ELEMENT_ARRAY_BUFFER) vaoState(G.boundVao).element = buf;
        else if (target === E.ARRAY_BUFFER) G.binds.set("ARRAY", buf);
      };
      case "getError": return () => 0;
      case "activeTexture": return (unit) => { G.activeUnit = unit - E.TEXTURE0; };
      case "texImage2D": return (target, level, internalFormat, w, h) => {
        const t = G.textures.get(G.binds.get(G.activeUnit));
        if (t) { t.format = internalFormat; t.w = w; t.h = h; }
      };
      // a sub-upload must fit the texture it writes (real GL: INVALID_VALUE and nothing written)
      case "texSubImage2D": return (target, level, x, y, w, h) => {
        const t = G.textures.get(G.binds.get(G.activeUnit));
        if (t && t.w !== undefined && (x + w > t.w || y + h > t.h)) {
          G.subOverflow.push(`${w}x${h} at ${x},${y} into ${t.w}x${t.h}`);
        }
        G.lastSub = { w, h, texW: t ? t.w : undefined, texH: t ? t.h : undefined };
      };
      case "texParameteri": return (target, pname, param) => {
        const t = G.textures.get(G.binds.get(G.activeUnit));
        if (!t) return;
        if (pname === E.TEXTURE_MIN_FILTER) t.min = param;
        if (pname === E.TEXTURE_MAG_FILTER) t.mag = param;
        if (pname === E.TEXTURE_COMPARE_MODE) t.compare = param;
      };
      case "bindFramebuffer": return (target, fb) => { G.boundFbo = fb; };
      case "framebufferTexture2D": return (target, attachment, textarget, tex) => {
        const f = G.fbos.get(G.boundFbo);
        if (!f) return;
        if (attachment === E.COLOR_ATTACHMENT0) f.color = tex;
        if (attachment === E.DEPTH_ATTACHMENT) f.depthTex = tex;
      };
      case "framebufferRenderbuffer": return (target, attachment) => {
        const f = G.fbos.get(G.boundFbo);
        if (f && attachment === E.DEPTH_ATTACHMENT) f.depthRB = true;
      };
      case "checkFramebufferStatus": return () => {
        const f = G.fbos.get(G.boundFbo);
        if (f) { f.checked++; f.status = E.FRAMEBUFFER_COMPLETE; }
        return E.FRAMEBUFFER_COMPLETE;
      };
      case "viewport": return (x, y, w, h) => { G.viewport = [x, y, w, h]; };
      case "drawArrays": return (mode, first, count) => recordDraw("drawArrays", count);
      case "drawElements": return (mode, count) => recordDraw("drawElements", count);
      case "drawElementsInstanced": return (mode, count, type, off, instances) => recordDraw("drawElementsInstanced", instances, count, true);
      case "drawArraysInstanced": return (mode, first, count, instances) => recordDraw("drawArraysInstanced", instances, count, true);
      case "getShaderParameter": case "getProgramParameter": return () => true;
      case "getShaderInfoLog": case "getProgramInfoLog": return () => "";
      case "getUniformLocation": return () => ({ loc: true });
      case "uniform1f": return (l, a) => { guard("uniform1f", a); G.uniforms.push(a); };
      case "uniform1i": return (l, a) => guard("uniform1i", a);
      case "uniform3fv": return (l, v) => guardArr("uniform3fv", v);
      case "uniform4fv": return (l, v) => guardArr("uniform4fv", v);
      case "uniformMatrix4fv": return (l, t, m) => guardArr("uniformMatrix4fv", m);
      case "bufferData": return (t, d) => guardArr("bufferData", d);
      case "bufferSubData": return (t, o, d) => guardArr("bufferSubData", d);
      default: return () => {};
    }
  },
});

// Locations the instanced vertex program declares. Parsed from the shader so the
// check cannot drift away from the source.
function declaredLocations(src, needle) {
  const block = [...src.matchAll(/`(#version 300 es[\s\S]*?)`/g)].map((m) => m[1])
    .find((b) => b.includes(needle));
  if (!block) return null;
  return [...block.matchAll(/layout\s*\(\s*location\s*=\s*(\d+)\s*\)\s*in\s/g)].map((m) => +m[1]);
}
const INST_LOCS = declaredLocations(html, "iA") || [0, 1, 2, 3, 4, 5, 6, 7];
if (!INST_LOCS.length) fail("could not parse the instanced vertex shader's attribute locations");

function recordDraw(kind, count, elems, instanced) {
  // --- law 1: no draw may sample its own render target --------------------
  const attached = attachedTextures(G.boundFbo);
  for (const [unit, tex] of G.binds) {
    if (tex && attached.has(tex)) {
      fail(`draw samples texture ${tex} while it is attached to the bound framebuffer ` +
           `(feedback loop -> the draw is dropped on a real GPU)`);
      break;
    }
  }
  // --- law 2: the bound VAO must actually feed every attribute the shader reads
  if (instanced) {
    G.vaoChecks.instanced++;
    const st = vaoState(G.boundVao);
    const missing = [];
    // the locations the bound program actually reads (attribute-less programs,
    // e.g. instanced rain driven by gl_InstanceID, read none)
    const progLocs = G.program && G.program.vs
      ? [...G.program.vs.matchAll(/layout\s*\(\s*location\s*=\s*(\d+)\s*\)\s*in\s/g)].map((m) => +m[1])
      : INST_LOCS;
    for (const loc of progLocs) {
      const a = st.attrs.get(loc);
      if (!a || !a.enabled) missing.push(`attr ${loc} not enabled`);
      else if (!a.buffer) missing.push(`attr ${loc} has no buffer`);
    }
    const divisors = [...st.attrs.values()].filter((a) => a.enabled && (a.divisor || 0) > 0).length;
    if (divisors === 0 && progLocs.length) missing.push("no attribute has vertexAttribDivisor > 0 (nothing is per-instance)");
    if (missing.length) {
      G.vaoChecks.missing.push(missing.join(", "));
      if (G.vaoChecks.missing.length <= 2) {
        fail(`instanced draw with VAO ${vaoLabel(G.boundVao)} is invalid: ${missing.join("; ")} ` +
             `-> the shader reads garbage (0,0,0,1) and every instance collapses to the origin`);
      }
    }
  }
  G.draws.push({ kind, count, elems: elems || 0, fbo: G.boundFbo, viewport: G.viewport.slice(),
                 vao: G.boundVao, instanced: !!instanced });
}

// Captures everything the 2D HUD context draws, so text assertions are possible.
const hudLines = [];
const ctx2d = new Proxy({ canvas: { width: 1280, height: 720 } }, {
  get(t, prop) {
    if (prop in t) return t[prop];
    if (typeof prop !== "string") return undefined;
    if (/^(fillStyle|strokeStyle|lineWidth|font|globalAlpha|textAlign|lineCap|textBaseline)$/.test(prop)) return t[prop];
    if (prop === "createRadialGradient" || prop === "createLinearGradient") return () => ({ addColorStop() {} });
    if (prop === "measureText") return () => ({ width: 8 });
    if (prop === "fillText") return (text) => { hudLines.push(String(text)); };
    return (...args) => { for (const a of args) guard(`ctx2d.${prop}`, a); };
  },
  set(t, prop, v) { if (typeof v === "number") guard(`ctx2d.${prop}`, v); t[prop] = v; return true; },
});
function hudDump() { return hudLines.join(" | "); }

// ---- DOM stub -------------------------------------------------------------
const elements = new Map();
function makeEl(tag, id) {
  const el = {
    tagName: (tag || "div").toUpperCase(), id: id || "", style: {}, dataset: {},
    textContent: "", innerHTML: "", value: "0", className: "", children: [],
    width: 1280, height: 720, clientWidth: 1280, clientHeight: 720,
    _listeners: {},
    appendChild(c) { this.children.push(c); return c; },
    addEventListener(type, fn) { (this._listeners[type] = this._listeners[type] || []).push(fn); },
    removeEventListener(type, fn) { this._listeners[type] = (this._listeners[type] || []).filter((f) => f !== fn); },
    // test hook: run the handlers a real click would run
    fire(type) { for (const fn of (this._listeners[type] || []).slice()) fn({ type, target: el, preventDefault() {}, stopPropagation() {} }); },
    getContext(kind) { return kind === "2d" ? ctx2d : glStub; },
    getBoundingClientRect: () => ({ width: 1280, height: 720, left: 0, top: 0 }),
    querySelectorAll: () => [], insertBefore() {},
    requestPointerLock() {},
  };
  // classList backed by className, as in a browser
  const names = () => el.className.split(/\s+/).filter(Boolean);
  el.classList = {
    add(...c) { const n = names(); for (const x of c) if (!n.includes(x)) n.push(x); el.className = n.join(" "); },
    remove(...c) { el.className = names().filter((x) => !c.includes(x)).join(" "); },
    toggle(c, force) { const on = force === undefined ? !names().includes(c) : !!force; if (on) this.add(c); else this.remove(c); return on; },
    contains(c) { return names().includes(c); },
  };
  return el;
}
const documentStub = {
  getElementById(id) { if (!elements.has(id)) elements.set(id, makeEl("div", id)); return elements.get(id); },
  createElement(t) { return makeEl(t); },
  querySelectorAll: () => [],
  addEventListener() {},
  pointerLockElement: null,
};
const windowStub = {
  innerWidth: 1280, innerHeight: 720, devicePixelRatio: 1,
  addEventListener() {},
  __GRIDFALL_TRACE__: undefined, __GRIDFALL_BRAIN__: undefined,
};
const sandbox = {
  window: windowStub, document: documentStub,
  navigator: { getGamepads: () => [] },
  performance: { now: () => 1234.5 },
  console, Math, JSON, Set, Map, Number, String, Array, Object, Boolean,
  Float32Array, Uint8Array, Uint16Array, Uint32Array, DataView, TextEncoder, TextDecoder,
  FileReader: function FileReader() {},
  isFinite, parseFloat, parseInt,
  atob: (b) => Buffer.from(b, "base64").toString("binary"),
};
sandbox.globalThis = sandbox;
const context = vm.createContext(sandbox);

// ===========================================================================
//  2. boot
// ===========================================================================
const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
if (!scripts.length) { console.error(`FAIL ${file}: no <script> blocks`); process.exit(1); }
try {
  for (const src of scripts) vm.runInContext(src, context, { filename: "studio.js", timeout: 30000 });
} catch (e) {
  console.error(`FAIL ${file}: the studio threw while booting: ${e.message}\n${e.stack}`);
  process.exit(1);
}

// ---- GLSL: every u*/v* identifier must be declared -------------------------
function checkShaderSources(src) {
  const blocks = [...src.matchAll(/`(#version 300 es[\s\S]*?)`/g)].map((m) => m[1]);
  for (const b of blocks) {
    const declared = new Set();
    // a declarator may carry an array size: `uniform vec4 uLightPos[16], uLightCol[16];`
    for (const m of b.matchAll(/\b(?:uniform|in|out)\s+(?:[A-Za-z0-9_]+\s+)*([A-Za-z_][A-Za-z0-9_]*(?:\s*\[\s*\d+\s*\])?(?:\s*,\s*[A-Za-z_][A-Za-z0-9_]*(?:\s*\[\s*\d+\s*\])?)*)\s*;/g)) {
      for (const name of m[1].split(",")) declared.add(name.replace(/\[.*$/, "").trim());
    }
    for (const m of b.matchAll(/\b([uv][A-Z][A-Za-z0-9_]*)\b/g)) {
      if (!declared.has(m[1])) fail(`GLSL identifier '${m[1]}' is used but never declared`);
    }
  }
  if (blocks.length < 4) fail(`expected >=4 shader sources, found ${blocks.length}`);
  checkEmissiveLaw(blocks);
}

// The viewmodel (weapon parts, muzzle flash) is drawn with uUnlit = 1. The
// fragment shader computes self-illumination into `em`; if the unlit branch
// overrides the colour with plain albedo it silently discards that term, and a
// muzzle flash can then never be brighter than the gun it came from. A pixel
// test cannot prove this on its own - the in-world RTT screen is tone-map
// clipped to near-white too, so "the frame has bright pixels" is not evidence of
// anything - so the law is asserted on the shader source.
function checkEmissiveLaw(blocks) {
  const fs_ = blocks.find((b) => b.includes("uUnlit"));
  if (!fs_) { fail("no fragment shader declares uUnlit: the unlit path is missing"); return; }
  const unlit = fs_.split("\n").filter((l) => l.includes("uUnlit") && /col\s*=/.test(l));
  if (!unlit.length) { fail("the uUnlit branch does not assign col"); return; }
  if (!unlit.some((l) => /\bem\b/.test(l))) {
    fail("the unlit branch assigns col without the emissive term: a muzzle flash would "
      + "render no brighter than the weapon's albedo");
    return;
  }
  if (!/vec3\s+em\s*=/.test(fs_)) {
    fail("no separate `em` term in the fragment shader: self-illumination is folded into the "
      + "lit path only, so unlit surfaces can never glow");
    return;
  }
  pass("emissive law: the unlit path keeps its self-illumination term (col = base + em)");
}
checkShaderSources(html);

const trace = sandbox.window.__GRIDFALL_TRACE__;
const brain = sandbox.window.__GRIDFALL_BRAIN__;
const st = sandbox.window.__studio;
if (!trace || !Array.isArray(trace.samples) || !trace.samples.length) fail("no trace embedded (run scripts/pack_viewer.py)");
if (!brain || !Array.isArray(brain.w)) fail("concept-brain weights were not embedded");
if (!st || !sandbox.window.__studioReady) { console.error("FAIL studio: headless hooks missing"); process.exit(1); }
if (failures) process.exit(1);

// ===========================================================================
//  3. GL state law
// ===========================================================================
st.draw();     // one full frame: shadow -> mirror -> CCTV -> main -> viewmodel

if (!st.glOk()) fail("WebGL2 context was not created");

const depthTexes = [...G.textures.values()].filter((t) => DEPTH_FORMATS.has(t.format));
if (!depthTexes.length) fail("no depth texture was created - the shadow pass cannot be running");
for (const t of depthTexes) {
  if (t.min !== E.NEAREST || t.mag !== E.NEAREST) {
    fail(`depth texture ${t.id} uses ${t.min === E.LINEAR ? "LINEAR" : t.min}/${t.mag} filtering - ` +
         `in WebGL2 that makes the texture INCOMPLETE (it samples 0,0,0,1) and every fragment is shadowed`);
  }
  if (t.compare === E.COMPARE_REF_TO_TEXTURE) {
    fail(`depth texture ${t.id} sets TEXTURE_COMPARE_MODE while the shader declares sampler2D`);
  }
}
if (depthTexes.every((t) => t.min === E.NEAREST && t.mag === E.NEAREST)) {
  pass(`shadow depth texture is sample-complete (${depthTexes.length} depth texture(s), NEAREST)`);
}

const unchecked = [...G.fbos.values()].filter((f) => !f.checked);
if (unchecked.length) fail(`${unchecked.length} framebuffer(s) never went through checkFramebufferStatus`);
else pass(`all ${G.fbos.size} framebuffers completeness-checked`);

// the last draw of a frame must land on the canvas, not in an RTT target
const last = G.draws[G.draws.length - 1];
if (!last) fail("no draw calls reached the GL context");
else if (last.fbo !== null) fail("the final draw of the frame targets an offscreen framebuffer (canvas stays black)");
else if (last.viewport[2] !== G.canvas.width || last.viewport[3] !== G.canvas.height) {
  fail(`the final draw uses viewport ${last.viewport.join(",")} instead of the full canvas ` +
       `${G.canvas.width}x${G.canvas.height} (left over from an RTT pass)`);
} else pass(`final draw targets the default framebuffer at full canvas viewport (${G.canvas.width}x${G.canvas.height})`);

// ---- VAO / attribute diagnostics the driver would reject ------------------
try {
  const diag = st.glDiagnostics();
  const inst = diag.instanced || [];
  if (inst.length < 5) fail(`the instanced VAO declares ${inst.length} instance attributes, expected 5 (20-float record)`);
  for (const a of inst) {
    if (a.divisor !== 1) fail(`instance attribute ${a.loc} has divisor ${a.divisor} (must be 1)`);
    if (a.stride !== 80) fail(`instance attribute ${a.loc} stride is ${a.stride} bytes, expected 80 (20 floats)`);
    if (!a.buffer) fail(`instance attribute ${a.loc} has no buffer bound`);
  }
  if (diag.stride !== 80) fail(`instance stride is ${diag.stride}, expected 80`);
  if ("err" in diag && diag.err) fail(`gl.getError() = ${diag.err} after setting up the instanced VAO`);
  if (inst.every((a) => a.divisor === 1 && a.stride === 80 && a.buffer)) {
    pass(`instanced VAO: ${inst.length} x vec4 attributes, stride ${diag.stride} B, divisor 1 each`);
  }
  const bad = [...G.fbos.values()].filter((f) => f.checked && f.status !== E.FRAMEBUFFER_COMPLETE);
  if (bad.length) fail(`${bad.length} framebuffer(s) incomplete`);
} catch (e) {
  fail(`VAO diagnostics threw: ${e.message}`);
}

if (G.vaoChecks.missing.length) {
  fail(`${G.vaoChecks.missing.length} instanced draw(s) had an unusable VAO (first: ${G.vaoChecks.missing[0]})`);
} else if (G.vaoChecks.instanced > 0) {
  pass(`${G.vaoChecks.instanced} instanced draws with every shader attribute enabled and bound in the bound VAO`);
}

const stats = st.drawStats();
if (stats.drawCalls < 8) fail(`only ${stats.drawCalls} draw calls per frame - passes are being skipped`);
if (stats.instances < 60) fail(`only ${stats.instances} instances drawn on frame 0 - the world is not populated`);
else pass(`${stats.drawCalls} draw calls / ${stats.instances} instances / ${stats.triangles} triangles on frame 0`);
if (stats.instances !== st.live ? false : false) { /* noop */ }

// ===========================================================================
//  4. software render: clip space + non-black fragments
// ===========================================================================
try {
  const proj = st.projectionProbe();
  if (proj.inFront < 100) fail(`only ${proj.inFront}/${proj.total} scene vertices are in front of the camera`);
  if (proj.inside < 20) fail(`only ${proj.inside}/${proj.total} scene vertices land inside clip space [-1,1]`);
  else pass(`projection: ${proj.inside}/${proj.total} vertices inside clip space, ${proj.inFront} in front`);

  const probe = st.softwareProbe({ w: 64, h: 36 });
  if (probe.hits < 300) fail(`software ray probe hit only ${probe.hits}/${probe.rays} rays - the camera sees nothing`);
  if (probe.black > 0) {
    fail(`${probe.black}/${probe.hits} software-shaded fragments are black (min luminance ${probe.minLum}); ` +
         `worst sample ${JSON.stringify(probe.minSample)}`);
  } else {
    pass(`software shade: ${probe.hits}/${probe.rays} rays hit geometry, 0 black, ` +
         `min luminance ${probe.minLum} (sun+shadow+headlamp all zero)`);
  }
  if (probe.minLum <= 0.15) fail(`dimmest surface luminance ${probe.minLum} <= 0.15 threshold`);
} catch (e) {
  fail(`software render probe threw: ${e.message}\n${e.stack}`);
}

// ===========================================================================
//  5. live gameplay
// ===========================================================================
const L = st.live;
try {
  if (!L.on) fail("PLAY LIVE is not the default mode on boot");
  else pass("PLAY LIVE is the default mode");

  const p0 = L.player.pos.slice();
  if (!L.player.grounded) fail("the player does not spawn on the ground");
  // real-unit movement: from standing, friction-limited acceleration to the jog
  // pace, then steady at it: d(1 s) = v - v^2 / (2a)
  const RU = st.rules;
  st.simulate(1.0, { w: true });
  const walked = Math.hypot(L.player.pos[0] - p0[0], L.player.pos[2] - p0[2]);
  const vNow = Math.hypot(L.player.vel[0], L.player.vel[2]);
  const want = RU.walk - (RU.walk * RU.walk) / (2 * RU.accel);
  if (!(Math.abs(walked - want) < 0.25) || !(Math.abs(vNow - RU.walk) < 0.05))
    fail(`one second of jogging covered ${walked.toFixed(2)} m at ${vNow.toFixed(2)} m/s (expected ${want.toFixed(2)} m, ${RU.walk} m/s)`);
  else pass(`walk: ${walked.toFixed(2)} m in 1 s from standing (${RU.accel} m/s^2 to a ${RU.walk} m/s jog, g ${-RU.gravity} m/s^2)`);
  // momentum: let go and she slides to a stop within v^2 / (2 * brake), not instantly
  const pStop = L.player.pos.slice();
  st.simulate(1.0, { w: false });
  const slid = Math.hypot(L.player.pos[0] - pStop[0], L.player.pos[2] - pStop[2]);
  const stopD = (RU.walk * RU.walk) / (2 * RU.brake);
  if (!(slid > stopD * 0.6 && slid < stopD * 1.4) || Math.hypot(L.player.vel[0], L.player.vel[2]) > 1e-3)
    fail(`stopping from a jog took ${slid.toFixed(2)} m (expected about ${stopD.toFixed(2)} m, then at rest)`);
  else pass(`stop: ${slid.toFixed(2)} m to rest from ${RU.walk} m/s (friction-limited ${RU.brake} m/s^2)`);

  // stair climb onto the 4.2 m deck
  st.teleport(8.2, 0.0, 0.0); st.aim(Math.PI / 2, 0);
  st.simulate(4.0, { w: true });
  if (L.player.pos[1] < 4.1) fail(`the player could not climb the staircase (y=${L.player.pos[1].toFixed(2)}, need 4.2)`);
  else pass(`stair climb: reached y=${L.player.pos[1].toFixed(2)} on the deck`);

  // jump: a standing jump lifts the body v^2 / 2g (about 0.45 m), air time 2v/g
  st.simulate(1.0, { w: false });
  const yGround = L.player.pos[1];
  L.input.keys[" "] = true; st.simulate(1 / 60); L.input.keys[" "] = false;
  let apex = 0, air = 1;
  for (let i = 0; i < 90 && !L.player.grounded; i++) { st.simulate(1 / 60); air++; apex = Math.max(apex, L.player.pos[1] - yGround); }
  const apexWant = (RU.jump * RU.jump) / (2 * -RU.gravity), airWant = (2 * RU.jump) / -RU.gravity * 60;
  if (!(Math.abs(apex - apexWant) < 0.04) || !(Math.abs(air - airWant) < 4))
    fail(`jump: apex ${apex.toFixed(3)} m in ${air} ticks (expected ${apexWant.toFixed(3)} m, ${airWant.toFixed(0)} ticks)`);
  else pass(`jump: ${apex.toFixed(2)} m apex, ${(air / 60).toFixed(2)} s in the air (g ${-RU.gravity} m/s^2)`);
  st.simulate(0.5);
  L.input.keys["c"] = true; st.simulate(0.05);
  const crouchEye = st.cam.pos[1] - L.player.pos[1];
  L.input.keys["c"] = false; st.simulate(0.3);
  if (crouchEye > 1.3) fail(`crouch did not lower the eye (${crouchEye.toFixed(2)} m)`);
  else pass(`crouch: eye at ${crouchEye.toFixed(2)} m`);

  // ---- HP starts at 100 and BOTH panels show the same number -------------
  st.liveReset();
  st.draw();
  const hpPanel = (elements.get("hp") || {}).textContent || "";
  if (!/^100\s*\/\s*0/.test(hpPanel.trim())) {
    fail(`sidebar shows hp/overcharge "${hpPanel}" on boot, expected "100 / 0"`);
  } else {
    pass(`boot state: HP 100 / overcharge 0 in the sidebar (${hpPanel.trim()})`);
  }
  if (L.player.hp !== 100) fail(`live player boots with hp ${L.player.hp}, expected 100`);
  // a damage value the recorded trace never contains: only live state can show it
  L.player.hp = 63;
  st.draw();
  const livePanel = ((elements.get("hp") || {}).textContent || "").trim();
  if (!livePanel.startsWith("63")) {
    fail(`sidebar shows "${livePanel}" after live damage to 63 hp - it is reading the trace, not the game`);
  } else {
    pass(`sidebar tracks live state (damaged to 63 -> shows "${livePanel}")`);
  }
  L.player.hp = 100;
  const hudText = hudDump();
  if (!/HP 100/.test(hudText)) fail(`the canvas HUD does not print HP 100 on boot (got "${hudText.match(/HP \d+/)}")`);
  else pass("boot state: canvas HUD prints HP 100 (same state object as the sidebar)");

  // spawn protection: the player cannot be shot before they can react
  if (!(L.player.spawnGuard > 0)) fail("no spawn protection at boot");

  // ---- death is recoverable -------------------------------------------
  st.liveReset();
  L.player.hp = 0;
  st.simulate(1 / 60, { w: false });
  if (!L.player.dead) fail("HP 0 did not put the player into the down state");
  st.draw();                       // the HUD only reflects state once redrawn
  const downHud = hudDump();
  if (!/KIRA DOWN/.test(downHud)) fail("the down state is not shown in the HUD");
  L.input.redeploy = true;
  st.simulate(1 / 60, { w: false });
  st.draw();
  if (L.player.dead) fail("[R] did not redeploy");
  if (L.player.hp !== L.player.hpMax) fail(`respawn left hp at ${L.player.hp}`);
  if (!(L.player.spawnGuard > 0)) fail("respawn gave no protection window");
  else pass(`respawn: down state -> [R] -> hp ${L.player.hp}, ${L.player.spawnGuard.toFixed(1)} s protection`);

  // dual-wield fire
  st.liveReset(); st.teleport(-20, 0, 0); st.aim(Math.PI / 2, 0);
  st.setWeapon("left", "9mm-suppressed"); st.setWeapon("right", "12ga-breacher");
  const a0 = L.weapons.left.ammo, a1 = L.weapons.right.ammo;
  st.fire("l"); st.fire("r");
  if (L.weapons.left.ammo !== a0 - 1) fail("left trigger did not consume left-hand ammo");
  if (L.weapons.right.ammo !== a1 - 1) fail("right trigger did not consume right-hand ammo");
  if (L.tracers.length < 1) fail("firing produced no tracer");
  if (L.weapons.left.flash <= 0 && L.weapons.right.flash <= 0) fail("firing produced no muzzle flash");
  else pass(`dual-wield: L ${a0}->${L.weapons.left.ammo}, R ${a1}->${L.weapons.right.ammo}, ` +
            `${L.tracers.length} tracer(s), muzzle flash lit`);

  // destruction: 12ga into the arcade column (box 10) and the drywall (box 15)
  st.teleport(0.4, 0, -3.0); st.aim(Math.PI / 2, 0);
  for (let i = 0; i < 6; i++) { L.weapons.right.cooldown = 0; L.weapons.right.ammo = 6; st.fire("r"); st.simulate(0.05); }
  if (L.destroyed.size < 1) fail("12ga breacher did not destroy any geometry");
  else pass(`destruction: boxes ${[...L.destroyed].sort((x, y) => x - y)} destroyed, ` +
            `${L.debris.length} debris pieces`);

  // WS-6: every shot, casing and structural failure is evaluated at Kira's ears
  // by the acoustics port and logged (the AudioContext itself is gate 25)
  if (!st.audio || !st.audio.available) fail("the studio has no GFAcoustics / GFAudio (viewer/shared/gridfall_audio.js not packed)");
  else {
    // spent brass falls ~1.5 m under 9.81 m/s^2 before it rings: give it time to land
    const brass = L.shells.length;
    st.simulate(1.2);
    const landed = L.shells.filter((c) => c.rest || c.sound).length;
    if (!(brass > 0) || !(landed > 0)) fail(`casings: ${brass} ejected, ${landed} landed (spent brass should drop and come to rest)`);
    else pass(`casings: ${brass} spent cases ejected right of the guns, ${landed} landed on the surface below and came to rest`);
    const kinds = {};
    for (const c of st.audio.log()) {
      kinds[c.kind] = (kinds[c.kind] || 0) + 1;
      if (!(c.gain >= 0 && c.gain <= 1 && c.lowpass > 0 && c.rt60 > 0 && Number.isFinite(c.lfe))) fail(`bad live cue ${JSON.stringify(c)}`);
    }
    const collapse = st.audio.log().find((c) => c.kind === 6);
    if (!kinds[2] || !kinds[3] || !kinds[11]) fail(`live fire did not log suppressed/shotgun/casing cues (${JSON.stringify(kinds)})`);
    else if (!collapse) fail("destroying a structural column logged no collapse cue");
    else if (!collapse.ducks || Math.abs(collapse.delay - 0.12) > 1e-9 || !(collapse.lfeHz >= 40 && collapse.lfeHz <= 60)) fail(`collapse cue lacks the hitstop/LFE contract: ${JSON.stringify(collapse)}`);
    else pass(`live audio cues: ${kinds[2]} suppressed, ${kinds[3]} shotgun, ${kinds[11]} casings, collapse ducks 120 ms with ${collapse.lfeHz} Hz LFE`);
  }

  // 40 mm: a real round (76 m/s under gravity), armed only past 14 m
  st.liveReset();
  L.player.spawnGuard = 99;
  st.teleport(-21.2, 0, 0); st.aim(Math.PI / 2, 0.02);
  st.setWeapon("right", "40mm-gl");
  const exp0 = L.explosions.length;
  st.fire("r");
  const inFlight = (L.grenades || []).length;
  st.simulate(1 / 60);
  const early = L.explosions.length - exp0;
  let flightTicks = 1;
  while ((L.grenades || []).length && flightTicks < 240) { st.simulate(1 / 60); flightTicks++; }
  const boomed = L.explosions.length - exp0;
  if (!(inFlight === 1) || early !== 0) fail(`40 mm: ${inFlight} round(s) in flight, ${early} explosion(s) on the first tick (it must fly, not hitscan)`);
  else if (!(boomed >= 1)) fail(`40 mm: the round flew ${flightTicks} ticks and never detonated`);
  else pass(`40 mm: round in flight ${(flightTicks / 60).toFixed(2)} s at 76 m/s under gravity, then detonated`);
  // under 14 m it is a dud
  st.liveReset(); L.player.spawnGuard = 99;
  const tg = L.agents[0];
  st.teleport(tg.pos[0] - 6, 0, tg.pos[2]); st.aim(Math.PI / 2, 0.08);
  st.setWeapon("right", "40mm-gl");
  const e1 = L.explosions.length; st.fire("r"); st.simulate(0.5);
  if (L.explosions.length !== e1) fail("40 mm: a round that hit inside 14 m exploded (it should not have armed)");
  else pass("40 mm: inside the 14 m arming distance the round is a dud");

  // venom time dilation (measured on the simulation clock, not on intent)
  st.liveReset();
  const t0 = L.time; st.simulate(1.0); const dtN = L.time - t0;
  st.liveReset(); const t1 = L.time; st.venom(); st.simulate(1.0); const dtV = L.time - t1;
  const ratio = dtV / Math.max(1e-6, dtN);
  if (Math.abs(ratio - 0.20) > 0.02) fail(`Venom world scale is ${ratio.toFixed(3)}, expected 0.20`);
  else pass(`Venom: world clock ${dtV.toFixed(3)} s per ${dtN.toFixed(3)} s real (0.20x)`);
  if (!L.venom.active) fail("Venom switched itself off during the measurement");
  if (st.audio && st.audio.available) {
    st.audio.clearLog();
    for (let i = 0; i < 4; i++) st.audio.frame(0.35);
    const beats = st.audio.log().filter((c) => c.kind === 9);
    if (beats.length < 2 || !beats.every((c) => c.lfeHz === 55 && c.lfe > 0.5)) fail(`Venom heartbeat: ${beats.length} beats logged`);
    else pass(`Venom heartbeat: ${beats.length} beats in 1.4 s, 55 Hz LFE`);
  }
  st.venom();

  // vehicle: walk to the tank's door, mount it, fire the main gun
  st.liveReset();
  const tank = L.vehicles.find((q) => q.spec.name === "TANK");
  const tdoor = tank.spec.W / 2 + 0.8;          // the left side of the hull
  st.teleport(tank.pos[0] + Math.cos(tank.yaw) * tdoor, tank.pos[1], tank.pos[2] - Math.sin(tank.yaw) * tdoor); st.aim(tank.yaw, 0);
  if (!st.mount()) fail("could not mount the tank from beside its hull");
  else if (!L.mount || L.mount.spec.name !== "TANK") fail(`mounted ${L.mount && L.mount.spec.name} instead of the TANK`);
  else {
    const eye = st.vehicles.eye(L.mount);
    if (Math.hypot(st.cam.pos[0] - eye[0], st.cam.pos[1] - eye[1], st.cam.pos[2] - eye[2]) > 1e-6 || eye[1] - L.mount.pos[1] < 2.9)
      fail(`mounted camera at ${st.cam.pos.map((x) => x.toFixed(2))}, the commander's hatch is at ${eye.map((x) => x.toFixed(2))}`);
    const va = L.mount.ammo;
    for (let i = 0; i < 3; i++) { L.mount.cooldown = 0; st.fire("l"); st.simulate(0.05); }
    if (va - L.mount.ammo < 3) fail("the main gun did not fire");
    if (L.explosions.length + L.tracers.length === 0) fail("the main gun produced no ordnance");
    else pass(`vehicle: TANK mounted from its side, camera at the hatch, ${va - L.mount.ammo} rounds fired, ${L.explosions.length} explosion(s)`);
    st.mount();
    const out = st.vehicles.reach(tank, L.player.pos[0], L.player.pos[2]);
    if (L.mount || out < 0.3 || out > 1.5) fail(`dismount left Kira ${out.toFixed(2)} m from the hull (mounted: ${!!L.mount})`);
  }

  // vehicles: ten types at real size, driven by real forces (open ground: no walls)
  {
    const V = st.vehicles, want = ["INTERCEPTOR", "APC", "TANK", "APACHE", "ARMORED SUV", "MOTORCYCLE", "TECHNICAL", "SWAT TRUCK", "SEDAN", "BOX TRUCK"];
    const names = want.map((_, i) => V.specs[i] && V.specs[i].name);
    if (names.join() !== want.join()) fail(`vehicle types: ${names.join(", ")}`);
    else if (Math.abs(V.specs[0].L - 4.95) > 1e-9 || Math.abs(V.specs[2].mass - 62000) > 1e-9 || Math.abs(V.specs[3].rotor - 7.3) > 1e-9)
      fail("vehicle sizes / masses are not the real-world figures");
    V.candidates(() => []);
    const run = (type, fn) => { st.liveReset(); const v = V.add(type, 0, 0, 0, 0, false); v.pos[1] = 0; return fn(v); };
    const hold = (v, secs, th, steer) => { for (let i = 0; i < Math.round(secs * 60); i++) { V.step(v, 1 / 60, th, steer, 0); v.pos[1] = 0; v.vy = 0; } };
    // 0-100 km/h: power over speed, capped by the launch and the tyres
    const t100 = run(0, (v) => { let t = 0; while (v.vel < 27.78 && t < 30) { hold(v, 1 / 60, 1, 0); t += 1 / 60; } return t; });
    const tTruck = run(9, (v) => { let t = 0; while (v.vel < 27.78 && t < 60) { hold(v, 1 / 60, 1, 0); t += 1 / 60; } return t; });
    // braking from 100 km/h at 0.85 mu g: v^2 / (2 a) metres
    const brake = run(8, (v) => { v.vel = 27.78; const z0 = v.pos[2]; let t = 0; while (v.vel > 0 && t < 20) { hold(v, 1 / 60, -1, 0); t += 1 / 60; } return v.pos[2] - z0; });
    const brakeWant = 27.78 * 27.78 / (2 * 0.85 * V.specs[8].mu * 9.80665);
    // cornering: full lock at 15 m/s stays inside the tyres' grip
    const latG = run(8, (v) => { v.vel = 15; hold(v, 2, 0.0001, 1); return v.vel * Math.abs(v.yawRate) / 9.80665; });
    // at rest a car cannot turn; a tank pivots on its tracks
    const carPivot = run(0, (v) => { hold(v, 1, 0, 1); return Math.abs(v.yaw); });
    const tankPivot = run(2, (v) => { hold(v, 1, 0, 1); return v.yaw; });
    // off the throttle it slows down and stops, never reverses by itself
    const coast = run(8, (v) => { v.vel = 10; hold(v, 30, 0, 0); return v.vel; });
    // a helicopter climbs at its rate and hovers when the collective is centred
    const heli = run(3, (v) => { v.pos[1] = 10; for (let i = 0; i < 180; i++) V.step(v, 1 / 60, 0, 0, 1); const climb = v.vy; for (let i = 0; i < 180; i++) V.step(v, 1 / 60, 0, 0, 0); return [climb, v.vy]; });
    V.candidates(null);
    if (!(t100 > 4.5 && t100 < 7.5)) fail(`interceptor 0-100 km/h in ${t100.toFixed(2)} s (a pursuit sedan: 5-7 s)`);
    else if (!(tTruck > 15 && tTruck < 40)) fail(`box truck 0-100 km/h in ${tTruck.toFixed(1)} s`);
    // (rolling resistance and air drag shorten it a little more)
    else if (!(brake > brakeWant * 0.9 && brake < brakeWant + 0.5)) fail(`sedan stops from 100 km/h in ${brake.toFixed(1)} m, brakes alone give ${brakeWant.toFixed(1)} m`);
    else if (!(latG > 0.6 && latG <= V.specs[8].mu + 1e-6)) fail(`sedan full lock at 15 m/s pulls ${latG.toFixed(2)} g`);
    else if (carPivot > 1e-9) fail(`a parked car turned ${carPivot.toFixed(3)} rad on the spot`);
    else if (!(tankPivot > 0.3 && tankPivot < 0.6)) fail(`tank pivot at rest: ${tankPivot.toFixed(3)} rad in 1 s`);
    else if (coast !== 0) fail(`coasting sedan ended at ${coast.toFixed(3)} m/s`);
    else if (!(heli[0] > 12 && heli[0] <= 12.7 + 1e-9) || Math.abs(heli[1]) > 1e-9) fail(`helicopter climb ${heli[0].toFixed(2)} m/s, then ${heli[1].toFixed(3)} m/s centred`);
    else pass(`vehicles: 10 types at real size; 0-100 km/h ${t100.toFixed(1)} s (interceptor) / ${tTruck.toFixed(0)} s (box truck); 100-0 in ${brake.toFixed(1)} m; ${latG.toFixed(2)} g cornering; tanks pivot, cars don't; heli climbs ${heli[0].toFixed(1)} m/s`);

    // the real courtyard: every parked vehicle stands clear, drives, and a wall stops it
    st.liveReset();
    let bad = L.vehicles.filter((v) => V.blocked(v, v.pos[0], v.pos[1], v.pos[2], v.yaw));
    if (bad.length) fail(`parked inside a wall: ${bad.map((v) => v.spec.name).join(", ")}`);
    const parkedHeli = L.vehicles.find((v) => v.spec.flying);
    if (!parkedHeli || Math.abs(parkedHeli.pos[1] - 4.2) > 1e-6) fail(`the helicopter is not standing on the roof (y ${parkedHeli && parkedHeli.pos[1]})`);
    L.vehicles.length = 0;
    const car = V.add(0, -16, 0, -12.6, Math.PI / 2, true);
    const door = car.spec.W / 2 + 0.8;
    st.teleport(car.pos[0] + Math.cos(car.yaw) * door, car.pos[1], car.pos[2] - Math.sin(car.yaw) * door);
    if (!st.mount()) fail("could not get into the interceptor");
    else {
      const x0 = car.pos[0];
      st.simulate(2.0, { w: true }); const moved = car.pos[0] - x0, sp = car.vel;
      st.simulate(2.5, { w: true });
      st.simulate(0.1, { w: false });
      const inside = V.obb(car.pos[0], car.pos[1], car.pos[2], car.spec.W / 2 - 0.02, car.spec.L / 2 - 0.02, car.yaw, car.spec.H, car.spec.clearance);
      if (!(moved > 8 && sp > 8)) fail(`interceptor in the courtyard: ${moved.toFixed(2)} m in 2 s at ${sp.toFixed(2)} m/s`);
      else if (inside) fail("interceptor drove into a wall");
      else if (!(car.hp < car.spec.hp)) fail("hitting the courtyard wall did no damage");
      else pass(`vehicle in the courtyard: ${moved.toFixed(1)} m in 2 s, stopped by the wall without passing into it (${Math.round(car.spec.hp - car.hp)} damage)`);
      st.mount();
    }
  }

  // vehicle edge cases from the post-beta review: a steering corner that grazes
  // a wall is not a head-on crash; a helicopter cannot sink into a ledge; the
  // mounted gun hits people; a parked car falls when its floor goes; tracers end
  {
    const V = st.vehicles, errs = [];
    const fake = (boxes) => V.candidates(() => boxes);
    const wallBox = (id, min, max) => ({ id, min, max, c: [(min[0] + max[0]) / 2, (min[1] + max[1]) / 2, (min[2] + max[2]) / 2],
      e: [(max[0] - min[0]) / 2, (max[1] - min[1]) / 2, (max[2] - min[2]) / 2], flags: 0, mat: 0 });
    // graze: a sedan at 20 m/s along a wall 2 cm off its left flank, steering a little into it
    st.liveReset(); L.vehicles.length = 0;
    const sedan = V.add(8, 0, 0, 0, 0, false); sedan.pos[1] = 0;
    const wx = sedan.spec.W / 2 + 0.02;
    fake([wallBox(90001, [wx, 0, -200], [wx + 1, 3, 200])]);
    sedan.vel = 20;
    for (let i = 0; i < 30; i++) { V.step(sedan, 1 / 60, 0.3, 0.15, 0); sedan.pos[1] = 0; sedan.vy = 0; }
    if (!(sedan.vel > 15) || sedan.hp < sedan.spec.hp) errs.push(`a grazing sedan was scored as a crash (${sedan.vel.toFixed(1)} m/s left, ${Math.round(sedan.spec.hp - sedan.hp)} damage)`);
    if (V.blocked(sedan, sedan.pos[0], sedan.pos[1], sedan.pos[2], sedan.yaw)) errs.push("the grazing sedan ended up inside the wall");
    // helicopter: descending beside a 6 m ledge it stops on top instead of sinking into it
    const heli = V.add(3, 0, 10, 0, 0, false); heli.pos[1] = 10;
    fake([wallBox(90002, [-20, 0, 3], [20, 6, 30])]);
    for (let i = 0; i < 600; i++) V.step(heli, 1 / 60, 0, 0, -1);
    if (V.blocked(heli, heli.pos[0], heli.pos[1], heli.pos[2], heli.yaw) || heli.pos[1] < 6 - 2e-3)
      errs.push(`the helicopter descended into a ledge (y ${heli.pos[1].toFixed(2)})`);
    V.candidates(null);
    // the mounted minigun hits a guard standing in the open in front of it
    st.liveReset(); L.vehicles.length = 0;
    const ic = V.add(0, -16, 0, -12.6, Math.PI / 2, true);
    st.teleport(ic.pos[0] + Math.cos(ic.yaw) * (ic.spec.W / 2 + 0.8), ic.pos[1], ic.pos[2] - Math.sin(ic.yaw) * (ic.spec.W / 2 + 0.8));
    if (!st.mount()) errs.push("could not get into the interceptor for the gun test");
    else {
      // on the gunner's sight line (the seat is off the centreline), chest at the crosshair
      const gd = L.agents[0], f = [Math.sin(ic.yaw), Math.cos(ic.yaw)], ey = V.eye(ic);
      gd.pos = [ey[0] + f[0] * 7, ic.pos[1], ey[2] + f[1] * 7]; gd.dead = false; const hp0 = gd.hp = gd.maxHp || 100;
      L.player.pitch = Math.atan2(gd.pos[1] + 1.05 - ey[1], 7);
      L.player.yaw = ic.yaw; ic.aim = 0; ic.lookYaw = ic.yaw;
      for (let i = 0; i < 4; i++) { ic.cooldown = 0; st.fire("l"); }
      if (!(gd.hp < hp0 || gd.dead)) errs.push(`the interceptor's minigun did not hurt a guard 7 m ahead (hp ${gd.hp})`);
      st.mount();
    }
    // tracers end: a second after the last shot none are left in flight
    st.simulate(1.2);
    if (L.tracers.length) errs.push(`${L.tracers.length} tracer(s) still drawn 1.2 s after the last shot`);
    // a parked car whose floor is destroyed falls
    st.liveReset(); L.vehicles.length = 0;
    const pc = V.add(8, -16, 0, -12.6, Math.PI / 2, true);
    st.simulate(0.1);
    const y0 = pc.pos[1], gone = [];
    for (let id = 0; id < 4096; id++) if (!L.destroyed.has(id)) { L.destroyed.add(id); gone.push(id); }
    st.simulate(1.0);
    for (const id of gone) L.destroyed.delete(id);
    if (!(pc.pos[1] < y0 - 1)) errs.push(`a parked car stayed at y ${pc.pos[1].toFixed(2)} after its floor was destroyed`);
    st.liveReset();
    if (errs.length) fail("vehicle edge cases: " + errs.join("; "));
    else pass("vehicle edge cases: a grazing car keeps its speed, the helicopter stops on a ledge, the mounted gun hits a guard, tracers end, a parked car falls when its floor goes");
  }

  // AI: detect, radio call, alarm, responders
  st.liveReset();
  const g = L.agents[0];
  st.teleport(g.pos[0], 0, g.pos[2] + 2.4); st.aim(Math.PI, 0);
  st.simulate(0.5);
  if (!g.los) fail("the guard cannot see a player standing in front of him");
  st.simulate(2.5);
  if (!L.alarm) fail(`the radio call never completed (state ${g.state}, heat ${L.heat.toFixed(2)})`);
  else pass(`AI: detected, radioed in, alarm raised, ${L.agents.length} hostiles active, heat ${L.heat.toFixed(2)}`);

  // the call is interruptible: kill the caller during the 1.5 s window
  st.liveReset();
  const g2 = L.agents[0];
  st.teleport(g2.pos[0], 0, g2.pos[2] + 2.4); st.aim(Math.PI, 0);
  st.simulate(0.4);
  for (let i = 0; i < 30 && !g2.dead; i++) {
    L.weapons.left.cooldown = 0; L.weapons.left.ammo = 15; st.fire("l"); st.simulate(1 / 60);
  }
  if (!g2.dead) fail("could not kill the radio caller");
  else if (L.alarm) fail("the alarm was raised even though the caller died inside the window");
  else pass("AI: killing the caller inside the window keeps the sector silent");

  // ATU at 6/6
  st.liveReset();
  L.heat = 5.99;
  const before = L.agents.length;
  const g3 = L.agents[0];
  st.teleport(g3.pos[0], 0, g3.pos[2] + 2.4); st.aim(Math.PI, 0);
  for (let i = 0; i < 80 && L.atuSpawned === 0; i++) {
    L.weapons.left.cooldown = 0; L.weapons.left.ammo = 15; st.fire("l"); st.simulate(1 / 60);
  }
  if (L.atuSpawned !== 6) fail(`ATU deployment produced ${L.atuSpawned} Venom Elites, expected 6`);
  else if (L.agents.length - before < 6) fail("ATU elites were counted but not added to the world");
  else pass(`ATU: 6 Venom Elites deployed at 6/6 heat (${before} -> ${L.agents.length} hostiles)`);
} catch (e) {
  fail(`live gameplay threw: ${e.message}\n${e.stack}`);
}

// ===========================================================================
//  5b. WS-7: content disclaimer gate, trailer mode, camera hitstop, console
// ===========================================================================
try {
  const L = st.live, G = st.bootGate, D = st.dev, H = st.camHit;
  if (!G || !D || !H || !st.trailer) fail("WS-7 hooks (bootGate / dev / camHit / trailer) are missing from __studio");
  // the gate is up at boot; a click is a hard cut into the game with the drill bus armed
  if (!G.state.shown) fail("the RATED M / content disclaimer gate is not shown at boot");
  if (!/RATED M/.test(html) || !/CONTENT DISCLAIMER/.test(html) || !/CLOSE-QUARTERS EXECUTIONS/.test(html) ||
      !/LAW-ENFORCEMENT CONTAINMENT/.test(html) || !/INTENSE TACTICAL VIOLENCE/.test(html))
    fail("the disclaimer text (rated M, violence, executions, law-enforcement containment) is incomplete");
  // nothing moves behind the card: the world starts at the cut
  const wasLive = L.on;
  st.setLiveMode(true);
  const tk0 = L.ticks;
  for (let i = 0; i < 30; i++) st.tick(1 / 30);
  const heldBehind = L.ticks === tk0;
  if (!heldBehind) fail(`the live world ran ${L.ticks - tk0} ticks behind the disclaimer`);
  if (!G.cut("click") || G.state.shown || G.state.via !== "click") fail("clicking the disclaimer did not cut into the game");
  else if ((() => { for (let i = 0; i < 15; i++) st.tick(1 / 30); return L.ticks === tk0; })()) fail("the world did not start after the cut");
  else if (st.audio.available && !st.audio.state.drill) fail("the cut did not arm the drill 808 bus");
  else if (!H.state.enabled) fail("the cut did not arm the camera hitstop");
  else if (G.cut("click")) fail("the gate cut twice");
  else pass("disclaimer: RATED M gate at boot holds the world (1 s, 0 ticks); one click cuts into play with the drill bus and camera hitstop armed");
  st.setLiveMode(wasLive); st.liveReset();
  // --trailer: the card holds ~3 s, then cuts by itself, 808 floor at tier 3
  G.state.shown = true; st.trailer.on = true; st.trailer.holdLeft = 3.2;
  for (let i = 0; i < 3; i++) G.step(1.0);
  const stillUp = G.state.shown;
  G.step(0.3);
  if (!stillUp || G.state.shown || G.state.via !== "trailer") fail(`trailer mode: held ${stillUp}, cut ${!G.state.shown} via ${G.state.via}`);
  else if (st.audio.available && st.audio.state.drillFloor !== 3) fail("trailer mode did not floor the drill at tier 3");
  else pass("trailer: the card holds 3.2 s then cuts on its own, drill floored at tier 3");
  st.trailer.on = false; st.audio.state.drillFloor = 0;

  // console parser: the C++ suite's accept / reject lists, same verdicts
  const good = ["god", "GOD on", "god off", "venom_inf", "venom_trigger", "set_heat 0", "set_heat 6",
    "set_ai normal", "set_ai Detection", "set_ai alert", "set_ai evasion", "set_ai searching",
    "spawn_veh car", "spawn_veh apc", "spawn_veh heli", "spawn_veh tank", "demolish", "demolish 12.5",
    "give_all", "noclip", "  noclip   1 ", "timescale 0.05", "timescale 2", "help",
    "tip 4 -2", "TIP -12.5 3e1", "tip 9999 -9999"];
  const bad = ["", "   ", "godmode", "god maybe", "set_heat", "set_heat 7", "set_heat 2.5", "set_heat x",
    "set_ai panic", "spawn_veh boat", "demolish -1", "demolish 0", "demolish 9 9",
    "timescale 0.01", "timescale 2.5", "timescale fast", "give_all now", "venom_trigger 1",
    "tip", "tip 4", "tip 4 x", "tip 1e4 0", "tip 0 -10000", "tip nan 0"];
  const wrongYes = good.filter((l) => D.parse(l).err), wrongNo = bad.filter((l) => !D.parse(l).err);
  if (wrongYes.length || wrongNo.length) fail(`console parser disagrees with C++: rejected ${JSON.stringify(wrongYes)}, accepted ${JSON.stringify(wrongNo)}`);
  else if (D.parse("timescale 0.25").i !== 250 || D.parse("set_ai evasion").i !== 8 || D.parse("spawn_veh heli").i !== 3 ||
           D.parse("tip -12.5 4").f !== -12.5 || D.parse("tip -12.5 4").g !== 4)
    fail("console parser encodes arguments differently from C++");
  else pass(`console: parser matches C++ on ${good.length} accepted and ${bad.length} refused lines`);

  // god: a forced firefight costs Kira nothing
  st.liveReset();
  D.exec("set_ai alert");
  const g0 = L.agents[0];
  st.teleport(g0.pos[0], 0, g0.pos[2] + 3.0); st.aim(Math.PI, 0);
  L.player.spawnGuard = 0;
  st.simulate(6);
  const mortal = L.player.hp;
  st.liveReset();
  D.exec("god");
  D.exec("set_ai alert");
  const g1 = L.agents[0];
  st.teleport(g1.pos[0], 0, g1.pos[2] + 3.0); st.aim(Math.PI, 0);
  L.player.spawnGuard = 0;
  st.simulate(6);
  if (!(mortal < 100)) fail(`console god: the control fight did not hurt Kira (hp ${mortal})`);
  else if (L.player.hp !== 100) fail(`console god: Kira lost health (${L.player.hp})`);
  else pass(`console god: 6 s under fire, ${(100 - mortal).toFixed(0)} hp lost without it, none with it`);
  D.exec("god off");

  // venom_trigger / venom_inf
  st.liveReset();
  L.venom.charge = 0.0;
  const tr = D.exec("venom_trigger");
  const surged = L.venom.active && L.player.hp === 200 && L.player.hpMax === 200;
  D.exec("venom_inf on");
  st.simulate(30);
  const held = L.venom.active && L.venom.charge === 1;
  D.exec("venom_inf off");
  st.simulate(8);
  if (!tr.ok || !surged) fail(`console venom_trigger: active ${L.venom.active}, hp ${L.player.hp}/${L.player.hpMax}`);
  else if (!held) fail("console venom_inf: Venom did not hold for 30 s at a full meter");
  else if (L.venom.active || L.player.hpMax !== 100) fail("console venom_inf off: the dose did not run out and restore 100 max HP");
  else pass("console venom: trigger injects at an empty meter (200/200 HP), venom_inf holds it 30 s, off lets it run out");

  // set_heat / set_ai
  st.liveReset();
  D.exec("set_heat 6");
  const atu = L.atuSpawned;
  D.exec("set_heat 0");
  const calm = !L.alarm && L.heat === 0 && L.agents.filter((x) => !x.dead).every((x) => x.state === "patrol" && x.alert === 0);
  D.exec("set_ai alert");
  const hot = L.alarm && L.agents.filter((x) => !x.dead).every((x) => x.state === "engage");
  D.exec("set_ai searching");
  if (atu !== 6) fail(`console set_heat 6 deployed ${atu} ATU elites`);
  else if (!calm) fail("console set_heat 0 did not stand the sector down");
  else if (!hot) fail("console set_ai alert did not put every guard into engage with the alarm up");
  else if (L.sector !== "SEARCHING") fail("console set_ai searching did not set the sector phase");
  else pass("console set_heat 6 -> 6 ATU elites, set_heat 0 -> NORMAL, set_ai alert / searching drive every guard");

  // spawn_veh, demolish, give_all, noclip, timescale
  st.liveReset();
  st.aim(0.5, 0);
  const nv = L.vehicles.length;
  D.exec("spawn_veh heli");
  const v = L.vehicles[L.vehicles.length - 1];
  const vd = Math.hypot(v.pos[0] - L.player.pos[0], v.pos[2] - L.player.pos[2]);
  const breakable = st.state.boxRecords.filter((b) => b.flags & 34).length;
  D.exec("demolish 200");
  const downed = st.state.boxRecords.filter((b) => (b.flags & 34) && L.destroyed.has(b.id)).length;
  const vWant = v.spec.L / 2 + 3;                // clear of her: half the airframe + 3 m
  if (L.vehicles.length !== nv + 1 || v.type !== 3 || Math.abs(vd - vWant) > 1e-6) fail(`console spawn_veh heli: ${L.vehicles.length - nv} spawned at ${vd.toFixed(2)} m, expected ${vWant.toFixed(2)} m`);
  else if (downed !== breakable || breakable < 4) fail(`console demolish 200: ${downed}/${breakable} breakable boxes down`);
  else pass(`console spawn_veh heli lands ${vWant.toFixed(2)} m ahead; demolish 200 drops all ${breakable} breakable boxes`);
  if (H.state.count < 1) fail("a structural collapse did not trigger the camera hitstop");
  else {
    // the world holds 120 ms, then the slam shakes the camera and it settles
    H.trigger();
    const t0 = L.ticks;
    const frozen = st.liveStep(0.05) === 0 && st.liveStep(0.05) === 0 && L.ticks === t0;
    st.liveStep(0.05);
    const cam0 = st.cam.pos.slice(), fov0 = st.cam.fov;
    const undo = H.shake();
    const moved = undo && (st.cam.pos[0] !== cam0[0] || st.cam.fov < fov0);
    if (undo) undo();
    const restored = st.cam.pos[0] === cam0[0] && st.cam.fov === fov0;
    for (let i = 0; i < 20; i++) st.liveStep(0.05);
    if (!frozen) fail("camera hitstop: the world kept ticking during the 120 ms hold");
    else if (!moved || !restored) fail("camera hitstop: the slam did not shake / restore the camera");
    else if (H.shake()) fail("camera hitstop: the shake never settled");
    else pass(`camera hitstop: ${H.state.count} collapse(s) froze the world 120 ms, then a shake + FOV punch that settles`);
  }
  st.liveReset();
  D.exec("give_all");
  L.weapons.left.cooldown = 0; st.fire("l"); st.simulate(1 / 60);
  const ammo = L.weapons.left.ammo, iff = L.player.iff;
  st.liveReset();
  st.aim(Math.PI / 2, 1.2);
  const y0 = L.player.pos[1];
  D.exec("noclip");
  st.simulate(2, { w: true });
  const y1 = L.player.pos[1];
  st.simulate(0.1, { w: false });
  D.exec("noclip off");
  D.exec("timescale 0.5");
  const tw = L.time;
  st.simulate(1);
  const dtw = L.time - tw;
  D.exec("timescale 1");
  if (ammo !== 999 || iff !== 2) fail(`console give_all: ammo ${ammo}, IFF ${iff}`);
  else if (!(y1 > y0 + 8)) fail(`console noclip: flew from y ${y0.toFixed(2)} to ${y1.toFixed(2)}`);
  else if (Math.abs(dtw - 0.5) > 1e-6) fail(`console timescale 0.5: the world clock moved ${dtw} s in 1 s`);
  else pass(`console give_all (999 rounds, IFF 2), noclip (+${(y1 - y0).toFixed(1)} m through the roof), timescale 0.5`);
  if (!D.toggle() || !D.state.open || D.toggle()) fail("the ~ console does not open and close");
  else if (!D.submit("set_heat 3").ok || D.state.log.length < 2 || D.state.commands < 10) fail("console submit did not log the line and its reply");
  else pass(`console: ~ opens / closes, ${D.state.commands} commands applied, ${D.state.log.length} log lines`);
  D.toggle(false); D.reset();

  // ---- the Grid's belief map (gate 27): guards hunt what they believe ----
  st.liveReset();
  const BG = L.belief;
  if (!BG || !BG.ready()) fail("belief: the live sandbox has no belief grid (is gridfall_belief.js packed?)");
  else {
    const tipReply = D.exec("tip 0 -12").text;
    st.simulate(1 / 60);
    const tipQ = BG.logOddsAt(0, -12);
    if (!/^tip \(0\.0, -12\.0\) - anecdotal report, trust 0\.10: \+0\.220 log-odds there at the next Grid tick$/.test(tipReply))
      fail(`belief tip: reply differs from the engine's console: "${tipReply}"`);
    else if (!(Math.abs(tipQ - 0.2197) < 0.002)) fail(`belief tip: the tip cell holds ${tipQ}, expected +0.2197 after one Grid tick`);
    else pass(`belief tip: same reply as the engine, +${tipQ.toFixed(4)} log-odds in a ${BG.cells}-cell grid after one Grid tick`);

    // An alerted guard who cannot see Kira (she is 400 m away) walks to the
    // Grid's lead (the 2 m cell 4 m west of him), not toward where she really is, and his own
    // "not here" erodes the lead once he stands in it.
    st.liveReset();
    D.exec("set_ai alert");
    st.teleport(300, 0, 300);
    L.player.spawnGuard = 99;
    const g = L.agents[0];
    const T = L.belief.cellCentre(L.belief.cellOf(g.pos[0] - 4, g.pos[2]));   // leads are cell centres
    for (let i = 0; i < 3; i++) L.belief.observe(T[0], T[1], L.belief.tune.lr_sight, 3, 1);
    st.simulate(1 / 60);
    const leadQ = L.belief.logOddsAt(T[0], T[1]);
    const d0 = Math.hypot(g.pos[0] - T[0], g.pos[2] - T[1]);
    st.simulate(3);
    const d1 = Math.hypot(g.pos[0] - T[0], g.pos[2] - T[1]);
    st.simulate(10);
    const laterQ = L.belief.logOddsAt(T[0], T[1]);
    const sum = L.beliefSum;
    if (!(leadQ >= 2.9444390)) fail(`belief hunt: three sightings did not lock the lead (${leadQ})`);
    else if (!(d1 < 1.0 && d1 < d0 - 2)) fail(`belief hunt: guard went from ${d0.toFixed(2)} m to ${d1.toFixed(2)} m of the lead (old behaviour walks toward Kira's true position)`);
    else if (!(laterQ < leadQ - 1)) fail(`belief hunt: the guard standing in the lead did not erode it (${leadQ.toFixed(2)} -> ${laterQ.toFixed(2)})`);
    else if (!sum || !(sum.updates > 700)) fail(`belief hunt: the grid was not revised on the Grid clock (${sum && sum.updates})`);
    else pass(`belief hunt: blind guard walks to the Grid's lead (${d0.toFixed(1)} -> ${d1.toFixed(1)} m), his "not here" erodes it ${leadQ.toFixed(2)} -> ${laterQ.toFixed(2)}, ${sum.updates} revisions`);
  }
  st.liveReset();
} catch (e) {
  fail(`WS-7 studio checks threw: ${e.message}\n${e.stack}`);
}

// ===========================================================================
//  5c. WS-8: photoreal renderer, licensed placeholder art, skeletons, wasm sim
// ===========================================================================
// The frame drawn in section 3 already went through the photoreal path (the stub
// does not identify as a software rasteriser), so the GL law above covers its
// shadow / prepass / SSAO / HDR / bloom / FXAA targets. Here: the art arrived
// intact, every skeleton binds and poses to finite matrices, the legacy
// fallback still obeys the same law, and the C++ simulation is embedded.
try {
  const P = st.photo, W = st.wasmSim, GF = sandbox.window.GFRender;
  if (!P || !W || !GF) throw new Error("WS-8 hooks (photo / wasmSim / GFRender) are missing");
  const ps = P.state();
  const wantModels = ["kira", "grid_police", "grid_atu", "lantern"];
  if (!ps.ok || !ps.active) fail(`photoreal renderer did not start: ${ps.reason || "inactive"}`);
  else if (ps.artFiles !== 5 || !wantModels.every((n) => ps.models.includes(n))) {
    fail(`placeholder art incomplete: ${ps.artFiles} files, models ${ps.models.join(",")}`);
  } else if (!ps.characters) fail("photoreal path has no skinned characters");
  else if (!ps.stats || !["shadow", "ssao", "hdr", "bloom", "post"].every((x) => ps.stats.passes.includes(x))) {
    fail(`photoreal frame skipped passes: ${ps.stats ? ps.stats.passes.join(",") : "no stats"}`);
  } else {
    pass(`photoreal frame: ${ps.stats.passes.join(" > ")}, ${ps.stats.draws} draws, ${ps.stats.lights} lights, ` +
         `${ps.stats.characters} skinned characters, models ${ps.models.join("/")}`);
  }
  // every embedded file carries its licence and holder (the gate refuses copyleft before packing)
  const okLic = new Set(["CC0-1.0", "MIT", "CC-BY-4.0", "CC-BY-3.0"]);
  const badCred = ps.credits.filter((c) => !okLic.has(c.license) || !c.copyright || !c.source || !/^[0-9a-f]{64}$/.test(c.sha256));
  if (ps.credits.length !== ps.artFiles || badCred.length) {
    fail(`art credits: ${ps.credits.length} for ${ps.artFiles} files, ${badCred.length} without a permissive licence / holder / source / pin`);
  } else pass(`art credits embedded: ${ps.credits.map((c) => `${c.asset} ${c.license}`).join(", ")}`);
  if (!ps.env || !(ps.env.w > 0) || !Array.isArray(ps.env.sh) || ps.env.sh.length !== 27 ||
      !ps.env.sh.every(Number.isFinite) || !(ps.env.sh[0] > 0)) fail("HDR environment did not decode to 9 finite SH coefficients");
  else pass(`HDR environment: ${ps.env.w}x${ps.env.h} RGBE -> SH9 + ${ps.env.levels} GGX prefilter levels`);

  // skeletons: inverse bind x rest global = identity, and each locomotion state poses to finite matrices
  const R = P.renderer();
  for (const name of ["kira", "grid_police", "grid_atu"]) {
    const sk = R.models[name] && R.models[name].skeleton;
    if (!sk) { fail(`${name}: no skeleton`); continue; }
    let worst = 0;
    for (let j = 0; j < sk.n; j++) {
      const e = GF.M.mul(sk.restGlobal[j], sk.ibm[j]);
      for (let k = 0; k < 16; k++) worst = Math.max(worst, Math.abs(e[k] - (k % 5 === 0 ? 1 : 0)));
    }
    const rest = R.pose(name, { state: "idle", time: 0 });
    const moved = {};
    let finite = true;
    for (const state of ["walk", "run", "aim", "dead"]) {
      const o = R.pose(name, { state, phase: 1.3, speed: state === "run" ? 6 : 2, time: 2.1, alert: state === "aim", aimPitch: 0.2 });
      let d = 0;
      for (let k = 0; k < o.skin.length; k++) {
        if (!Number.isFinite(o.skin[k])) finite = false;
        d = Math.max(d, Math.abs(o.skin[k] - rest.skin[k]));
      }
      moved[state] = d;
    }
    const still = Object.entries(moved).filter(([, d]) => d < 0.05).map(([k]) => k);
    if (sk.n < 80 || worst > 1e-5) fail(`${name}: ${sk.n} joints, inverse-bind x rest off identity by ${worst.toExponential(2)}`);
    else if (!finite) fail(`${name}: a pose produced NaN/Infinity skin matrices`);
    else if (still.length) fail(`${name}: pose ${still.join(",")} does not move the skeleton`);
    else pass(`${name}: ${sk.n} joints bind (IBM x rest = I within ${worst.toExponential(1)}), walk/run/aim/dead pose to finite matrices`);
  }

  // the legacy forward renderer is the software fallback: it must obey the same law
  P.set(false);
  const d0 = G.draws.length;
  st.draw();
  const lastL = G.draws[G.draws.length - 1];
  if (P.state().active) fail("photo.set(false) did not switch to the legacy renderer");
  else if (G.draws.length - d0 < 4) fail(`legacy fallback frame issued only ${G.draws.length - d0} draws`);
  else if (!lastL || lastL.fbo !== null || lastL.viewport[2] !== G.canvas.width || lastL.viewport[3] !== G.canvas.height) {
    fail("legacy fallback frame does not end on the default framebuffer at full viewport");
  } else pass(`legacy fallback frame: ${G.draws.length - d0} instanced draws (shadow, mirror, CCTV, main, viewmodel), ends on the canvas`);
  P.set(true);
  st.draw();
  if (!P.state().active) fail("photo.set(true) did not return to the photoreal renderer");

  // every agent of the busiest sample is a skinned body (no 16-row cap), and
  // Kira's stand-in appears for a detached camera but never from her own eyes
  {
    const live0 = st.live.on, follow0 = st.state.follow, cam0 = { pos: st.cam.pos.slice(), yaw: st.cam.yaw, pitch: st.cam.pitch };
    st.setLiveMode(false);
    st.state.follow = false;
    let kidx = 0, kmax = -1;
    trace.samples.forEach((smp, i) => { const n = (smp.a || []).length; if (n > kmax) { kmax = n; kidx = i; } });
    st.setSample(kidx);
    const kp = trace.samples[kidx].p;
    st.cam.pos[0] = kp[0]; st.cam.pos[1] = kp[1] + 1.55; st.cam.pos[2] = kp[2];
    G.lastSub = null; G.subOverflow.length = 0;
    st.draw();
    const own = P.state().stats || { models: {} };
    const boneUp = G.lastSub;                                  // the renderer's only sub-upload is the bone palette
    st.cam.pos[0] = kp[0] + 3; st.cam.pos[1] = kp[1] + 1.6; st.cam.pos[2] = kp[2];
    st.cam.yaw = -Math.PI / 2; st.cam.pitch = -0.1;            // looking back at her along -x
    st.draw();
    const out = P.state().stats || { models: {} };
    const kiraOwn = own.models.kira || 0, kiraOut = out.models.kira || 0;
    if (kmax <= 16) fail(`the busiest replay sample has only ${kmax} agents; the >16 character check needs more`);
    else if (own.characters !== kmax) fail(`sample ${kidx}: ${own.characters} skinned characters for ${kmax} agents (cap regression)`);
    else if (G.subOverflow.length) fail(`bone palette upload overflows its texture: ${G.subOverflow.join("; ")}`);
    else if (!boneUp || boneUp.w !== 512 || boneUp.h < kmax || boneUp.texH < boneUp.h)
      fail(`bone texture not grown for ${kmax} characters: last upload ${boneUp ? `${boneUp.w}x${boneUp.h} into ${boneUp.texW}x${boneUp.texH}` : "none"}`);
    else if (kiraOwn !== 0) fail("Kira's stand-in is drawn from her own eyes (first-person rule)");
    else if (kiraOut !== 1 || out.characters !== kmax + 1) fail(`detached camera: Kira drawn ${kiraOut}x, ${out.characters} characters for ${kmax} agents + Kira`);
    else pass(`characters: all ${kmax} agents of sample ${kidx} skinned (bone palette ${boneUp.w}x${boneUp.h} uploaded into a ${boneUp.texW}x${boneUp.texH} texture); Kira's stand-in drawn for a detached camera, not from her eyes`);
    st.cam.pos.splice(0, 3, ...cam0.pos); st.cam.yaw = cam0.yaw; st.cam.pitch = cam0.pitch;
    st.state.follow = follow0;
    if (live0) st.setLiveMode(true);
  }

  // a GridEd glTF drop is drawn on both renderers (the lantern GLB as the drop)
  {
    const art = sandbox.window.__GRIDFALL_ART__;
    const glb = Buffer.from(art.files["props/lantern.glb"], "base64");
    const imported = st.parseGltf("lantern.glb", glb.buffer.slice(glb.byteOffset, glb.byteOffset + glb.byteLength));
    const n0 = G.draws.length; st.draw(); const photoD = G.draws.slice(n0);
    P.set(false); const n1 = G.draws.length; st.draw(); const legacyD = G.draws.slice(n1); P.set(true);
    // the preview is the one non-instanced drawArrays of the imported triangle soup onto the canvas
    const hasPreview = (ds) => ds.some((d) => d.kind === "drawArrays" && !d.instanced && d.count === imported.tris * 3 && d.fbo === null);
    if (!imported || !(imported.tris > 0)) fail("GridEd glTF import of the lantern GLB returned no triangles");
    else if (!hasPreview(photoD)) fail("GridEd glTF preview is not drawn on the photoreal path");
    else if (!hasPreview(legacyD)) fail("GridEd glTF preview is not drawn on the forward renderer");
    else pass(`GridEd glTF preview: ${imported.tris} triangles drawn on the photoreal and the forward renderer`);
  }

  // the licence notices of the art and of the third-party code in the wasm
  // travel inside the page, verbatim; the list is fixed here, not read from the
  // manifest, so dropping a manifest entry cannot drop a notice unnoticed
  {
    const nm = html.match(/<script type="text\/plain" id="gf-third-party-notices">([\s\S]*?)<\/script>/);
    const REQUIRED = ["docs/licenses/rocketbox-LICENSE.md", "docs/licenses/wasi-libc-LICENSE.txt",
      "docs/licenses/wasi-libc-LICENSE-MIT.txt", "docs/licenses/musl-COPYRIGHT.txt", "docs/licenses/cloudlibc-LICENSE.txt",
      "docs/licenses/zig-LICENSE.txt", "docs/licenses/llvm-libcxx-LICENSE.txt", "docs/licenses/llvm-libcxxabi-LICENSE.txt",
      "docs/licenses/pcg-c-basic-LICENSE.txt"];
    const root = require("path").join(__dirname, "..", "..");
    const block = nm ? nm[1].replace(/<\\\//g, "</") : "";
    const miss = REQUIRED.filter((f) => !block.includes(fs.readFileSync(require("path").join(root, f), "utf8").trim()));
    if (nm && !block.includes("CC0-1.0")) miss.push("the CC0 credits");
    if (!nm) fail("the packed studio carries no third-party notices block (pack_viewer.py pack_notices)");
    else if (miss.length) fail(`third-party notices miss (verbatim): ${miss.join(" | ")}`);
    else pass(`third-party notices embedded verbatim (${block.length} chars): ${REQUIRED.length} licence texts + CC0 credits`);
    // ... and the page shows them: the button sits in the always-visible top bar and opens the panel
    const at = html.indexOf('id="noticesBtn"'), topAt = html.lastIndexOf('<div class="panel" id="top">', at);
    const nextPanel = html.indexOf('<div class="panel"', topAt + 1);
    const btn = sandbox.document.getElementById("noticesBtn"), box = sandbox.document.getElementById("notices");
    if (at < 0 || topAt < 0 || nextPanel < at) fail("the notices button is not in the always-visible top bar");
    else if (!btn || typeof btn.fire !== "function") fail("notices button element missing");
    else {
      // a browser exposes the text/plain script's body as the element's textContent
      sandbox.document.getElementById("gf-third-party-notices").textContent = nm ? nm[1] : "";
      btn.fire("click");
      const shown = box.classList.contains("on"), txt = sandbox.document.getElementById("noticesText").textContent || "";
      btn.fire("click");
      if (!shown || !txt.includes("Permission is hereby granted, free of charge") || !txt.includes("Nuxi"))
        fail(`clicking "notices" did not show them (panel on: ${shown}, ${txt.length} chars)`);
      else if (box.classList.contains("on")) fail("a second click did not close the notices panel");
      else pass(`"notices" button in the top bar opens the panel with the ${txt.length}-char notices and closes it again`);
    }
  }

  // the C++ simulation ships inside the page; its Node half (provenance,
  // embedding, golden hash under the packed host) is part of this hard gate
  {
    const { spawnSync } = require("child_process");
    const ws8 = spawnSync(process.execPath, [require("path").join(__dirname, "check_wasm_sim.js"), require("path").resolve(file), "--node-only"],
                          { encoding: "utf8", timeout: 120000 });
    const lines = String(ws8.stdout || "").trimEnd().split("\n");
    if (ws8.status !== 0) fail(`wasm simulation (Node half): ${lines.filter((l) => l.startsWith("FAIL")).join(" | ") || ws8.stderr || "exit " + ws8.status}`);
    else pass(`wasm simulation, Node half: ${lines.filter((l) => l.startsWith("  ok")).map((l) => l.slice(7)).join("; ")}`);
  }
  const ws = W.state();
  if (!W.available() || !ws.meta || !/^[0-9a-f]{64}$/.test(ws.meta.sha256 || "") || !(ws.meta.bytes > 100000)) {
    fail("the studio does not embed the wasm simulation (pack_viewer.py SIM marker)");
  } else if (ws.state !== "idle" && ws.state !== "done") fail(`wasm sim state is ${ws.state} before anything ran it`);
  else pass(`wasm simulation embedded: ${ws.meta.bytes} bytes, sha256 ${ws.meta.sha256.slice(0, 16)}, ${ws.meta.compiler}`);
} catch (e) {
  fail(`WS-8 studio checks threw: ${e.message}\n${e.stack}`);
}

// ===========================================================================
//  6. replay mode + editor tooling
// ===========================================================================
try {
  st.setLiveMode(false);
  if (st.live.on) fail("setLiveMode(false) did not return to the trace");
  const frames = trace.samples.length;
  const stride = Math.max(1, Math.floor(frames / 20));
  for (let i = 0; i < frames; i += stride) { st.setSample(i); st.tick(1 / 60); st.draw(); }
  st.setSample(frames - 1); st.draw();
  pass(`replay mode: scrubbed ${Math.ceil(frames / stride)} timeline draws`);

  // WS-6: steady playback plays the cues the C++ simulation evaluated
  if (st.audio && st.audio.available) {
    st.audio.clearLog();
    st.setSample(0); st.tick(0);
    let n = 0;
    for (let i = 1; i < frames; i++) { st.setSample(i); n += st.audio.replayCues(); }
    const all = st.audio.log();
    const traced = trace.samples.reduce((acc, smp, k) => acc + (k > 0 && smp.au ? smp.au.length : 0), 0);
    const kinds = new Set(all.map((c) => c.kind));
    if (n !== traced) fail(`replay played ${n} cues, the trace holds ${traced}`);
    else if (!kinds.has(1) || !kinds.has(6) || !kinds.has(10)) fail(`replay cues miss gunshot/collapse/snap kinds: ${[...kinds]}`);
    else pass(`replay audio: ${n} C++ cues played in order (kinds ${[...kinds].sort((x, y) => x - y).join(",")})`);
  }

  const visible = st.bakePVS();
  if (!(visible > 0 && visible < 4096)) fail(`PVS bake produced ${visible}/4096 sectors`);
  else pass(`PVS bake: ${visible}/4096 sectors visible`);

  const x = st.agentFeatures(trace.samples[Math.floor(frames / 2)], 0);
  const out = new Float32Array(16);
  st.evalBrain(x, out);
  let sum = 0; for (const v of out) sum += v;
  if (Math.abs(sum - 1) > 1e-3) fail(`concept distribution does not sum to 1 (${sum})`);
  for (let i = 0; i < 16; i++) st.steer.add[i] = 0;
  st.steer.add[9] = 6.0;
  st.evalBrain(x, out);
  let arg = 0; for (let i = 1; i < 16; i++) if (out[i] > out[arg]) arg = i;
  if (arg !== 9) fail(`steering VENOM_POP did not win the argmax (got ${arg})`);
  else pass("concept brain + activation steering");
  st.steer.add[9] = 0;

  st.state.mode = "edit"; st.draw(); st.state.mode = "play";
  pass("editor mode draws without throwing");

  // back to live for the final frame
  st.setLiveMode(true);
  st.draw();
} catch (e) {
  fail(`replay/editor path threw: ${e.message}\n${e.stack}`);
}

if (G.nan > 0) fail(`${G.nan} NaN/Infinity values reached the GL or 2D context`);
if (G.draws.length < 20) fail(`only ${G.draws.length} GL draws across the whole run`);

if (failures === 0) {
  console.log(`PASS studio: GL state law ok (${G.textures.size} textures, ${G.fbos.size} FBOs, ` +
              `${G.draws.length} draws), software render non-black, live play + replay + editor ok, no NaN`);
}
process.exit(failures === 0 ? 0 : 1);
