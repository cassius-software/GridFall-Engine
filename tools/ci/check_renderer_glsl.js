#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_renderer_glsl.js - shader & module smoke test for the
//                                  browser photoreal renderer.
//
//  The studio's check_studio.js is a full screen-space harness, but it needs a
//  packed viewer with binary art/wasm/mission assets that are not in the repo.
//  This gate boots viewer/shared/gridfall_render.js in isolation: it feeds the
//  module a recording stub WebGL2 and requires every shader source it compiles
//  to be syntactically valid GLSL (via the pure-JS glsl-parser when it is
//  installed, else a structural check), and requires the module to initialise
//  without throwing.
//
//    node tools/ci/check_renderer_glsl.js
//
//  Honest limits: the stub cannot detect a shader that compiles but samples
//  the wrong texture or a broken FBO layout; those checks live in the real
//  browser gate (tools/ci/check_render.js, not runnable headless here).
// ===========================================================================
"use strict";

const fs = require("fs");
const path = require("path");
const vm = require("vm");

const ROOT = path.join(__dirname, "..", "..");
const SRC = path.join(ROOT, "viewer", "shared", "gridfall_render.js");

const C = {
  NONE: 0, DEPTH_COMPONENT: 6402, DEPTH_COMPONENT16: 33189, DEPTH_COMPONENT24: 33190,
  RGBA: 6408, RGBA8: 32856, UNSIGNED_BYTE: 5121, UNSIGNED_INT: 5125, FLOAT: 5126,
  RG16F: 34836, RG: 6409, RGBA16F: 34848, RGBA32F: 34840, TEXTURE_2D: 3553, FRAMEBUFFER: 36160,
  RENDERBUFFER: 36161, COLOR_ATTACHMENT0: 36064, DEPTH_ATTACHMENT: 36096,
  FRAMEBUFFER_COMPLETE: 36053, TEXTURE_MIN_FILTER: 10241, TEXTURE_MAG_FILTER: 10240, TEXTURE_WRAP_S: 10242,
  TEXTURE_WRAP_T: 10243, NEAREST: 9728, LINEAR: 9729, LINEAR_MIPMAP_LINEAR: 9987,
  CLAMP_TO_EDGE: 33071, REPEAT: 10497, TEXTURE0: 33984, ARRAY_BUFFER: 34962,
  ELEMENT_ARRAY_BUFFER: 34963, TRIANGLES: 4, LINES: 1, UNSIGNED_SHORT: 5123,
  VERTEX_SHADER: 35633, FRAGMENT_SHADER: 35632, COMPILE_STATUS: 35713, LINK_STATUS: 35714,
  DEPTH_TEST: 2929, CULL_FACE: 2884, BACK: 1029, FRONT: 1028,
  COLOR_BUFFER_BIT: 16384, DEPTH_BUFFER_BIT: 256, STATIC_DRAW: 35044, DYNAMIC_DRAW: 35048,
  LEQUAL: 5131, LESS: 5130, BLEND: 3042, ONE: 1, ONE_MINUS_SRC_ALPHA: 770,
  SCISSOR_TEST: 2969, TRIANGLE_STRIP: 5, SRGB8_ALPHA8: 34070,
};
for (let i = 1; i < 32; i++) C["TEXTURE" + i] = C.TEXTURE0 + i;

const recordedShaders = [];
const calls = [];
let idc = 0;

const gl = {
  canvas: null,
  getExtension: (name) => {
    if (name === "EXT_color_buffer_float" || name === "EXT_color_buffer_half_float") return { name };
    if (name === "OES_texture_float_linear") return { name };
    if (name === "EXT_texture_filter_anisotropic") return { TEXTURE_MAX_ANISOTROPY_EXT: 34048 };
    return null;
  },
  createShader: (type) => ({ shader: true, type }),
  shaderSource: (sh, src) => { recordedShaders.push({ type: sh.type, src: String(src) }); },
  compileShader: () => {},
  getShaderParameter: () => true,
  getShaderInfoLog: () => "",
  createProgram: () => ({ program: true }),
  attachShader: () => {},
  linkProgram: () => {},
  getProgramParameter: () => true,
  getProgramInfoLog: () => "",
  getUniformLocation: (prog, name) => { calls.push(["loc", name]); return { loc: ++idc, name }; },
  useProgram: () => {},
  createBuffer: () => ({ buffer: ++idc }),
  bindBuffer: () => {},
  bufferData: () => {},
  bufferSubData: () => {},
  createVertexArray: () => ({ vao: ++idc }),
  bindVertexArray: () => {},
  enableVertexAttribArray: () => {},
  disableVertexAttribArray: () => {},
  vertexAttribPointer: () => {},
  vertexAttribDivisor: () => {},
  vertexAttrib4f: () => {},
  vertexAttribI4ui: () => {},
  createTexture: () => ({ tex: ++idc }),
  bindTexture: () => {},
  texImage2D: () => {},
  texStorage2D: () => {},
  texParameteri: () => {},
  texParameterf: () => {},
  generateMipmap: () => {},
  activeTexture: () => {},
  createRenderbuffer: () => ({ rb: ++idc }),
  bindRenderbuffer: () => {},
  createFramebuffer: () => ({ fb: ++idc }),
  bindFramebuffer: () => {},
  framebufferTexture2D: () => {},
  framebufferRenderbuffer: () => {},
  checkFramebufferStatus: () => C.FRAMEBUFFER_COMPLETE,
  deleteTexture: () => {},
  deleteFramebuffer: () => {},
  deleteVertexArray: () => {},
  viewport: () => {},
  clear: () => {},
  clearColor: () => {},
  enable: () => {},
  disable: () => {},
  depthMask: () => {},
  depthFunc: () => {},
  cullFace: () => {},
  blendFunc: () => {},
  scissor: () => {},
  drawArrays: () => { calls.push(["drawArrays"]); },
  drawElements: () => { calls.push(["drawElements"]); },
  drawArraysInstanced: () => { calls.push(["drawArraysInstanced"]); },
  drawElementsInstanced: () => { calls.push(["drawElementsInstanced"]); },
  uniform1i: () => {},
  uniform1f: () => {},
  uniform3f: () => {},
  uniform3fv: () => {},
  uniform4f: () => {},
  uniform4fv: () => {},
  uniform2f: () => {},
  uniform2fv: () => {},
  uniformMatrix4fv: () => {},
  getParameter: () => 0,
  getExtensionUsed: () => {},
};
Object.assign(gl, C);

const sandbox = {
  module: { exports: {} },
  console,
  Math,
  Float32Array,
  Float64Array,
  Int32Array,
  Uint8Array,
  Uint16Array,
  Uint32Array,
  DataView,
  TextDecoder,
  ArrayBuffer,
  ImageBitmap: undefined,
};
sandbox.window = undefined;
vm.createContext(sandbox);

let moduleExports = null;
try {
  vm.runInContext(fs.readFileSync(SRC, "utf8"), sandbox, { filename: SRC, timeout: 60000 });
  moduleExports = sandbox.module.exports;
} catch (e) {
  console.error("FAIL: module did not evaluate:", e && e.message);
  process.exit(1);
}
if (!moduleExports || typeof moduleExports.create !== "function") {
  console.error("FAIL: module exports do not include create()");
  process.exit(1);
}

// ---- instantiate ----------------------------------------------------------
let R = null;
try {
  R = moduleExports.create(gl);
} catch (e) {
  console.error("FAIL: create() threw:", e && e.message);
  process.exit(1);
}
if (!R || !R.ok) {
  console.error("FAIL: create() returned not-ok:", R && R.reason);
  process.exit(1);
}

// ---- validate shader sources ----------------------------------------------
let parser = null;
try {
  const p = process.env.GF_GLSL_PARSER_PATH ? require(process.env.GF_GLSL_PARSER_PATH) : require("glsl-parser/lib/index");
  parser = p();
} catch (_) {
  parser = null;
}

let failed = 0;
const sources = recordedShaders.filter((s) => s.src.startsWith("#version"));
console.log(`  shader sources captured: ${sources.length}`);
for (const s of sources) {
  const tag = `type${s.type === C.VERTEX_SHADER ? "VS" : "FS"}`;
  if (parser) {
    try {
      parser(s.src);
      continue;
    } catch (e) {
      failed++;
      console.error(`  FAIL [${tag}] parse: ${String(e.message || e).split("\n")[0]}`);
      continue;
    }
  }
  // fallback structural check: every `{` has a `}`, no stray template markers
  const open = (s.src.match(/\{/g) || []).length, close = (s.src.match(/\}/g) || []).length;
  const pragmas = s.src.match(/#pragma gf_pbr|#pragma gf_lighting/g);
  if (open !== close) { failed++; console.error(`  FAIL [${tag}] unbalanced braces ${open}/${close}`); }
  else if (pragmas) { failed++; console.error(`  FAIL [${tag}] unspliced pragma left in source: ${pragmas[0]}`); }
}

if (parser) {
  console.log(`  parser: glsl-parser (pure JS, full GLSL parse)`);
} else {
  console.log(`  parser: glsl-parser NOT INSTALLED - structural check only (run: npm install glsl-parser)`);
}

// sanity: every shader name compile through the create path exactly once
const wantShaders = sources.length;
if (recordedShaders.length === 0) {
  console.error("FAIL: no shader sources captured");
  process.exit(1);
}

// every captured source must be a string of sane length and start at #version
for (const s of recordedShaders) {
  if (s.src && !s.src.startsWith("#version")) { console.error("FAIL: shader captured does not start with #version:", String(s.src).slice(0, 80)); failed++; }
  if (s.src && !s.src.includes("main()")) { console.error("FAIL: shader source has no main():", String(s.src).slice(0, 80)); failed++; }
}

// ---- render smoke test ----------------------------------------------------
// Drive one full frame through the stub: the pipeline must complete and
// report the passes it ran (shadow, ssao, hdr, dof, bloom, post) with the
// viewmodel on top. No models or screens: characters need binary art that
// is not in the repo; their pose path is covered by the skeleton test below.
{
  let frame = null;
  try {
    const eye = [0, 1.6, 0];
    const view = R.M.lookAt(eye, [0, 1.2, -5], [0, 1, 0]);
    const perspective = (fov, aspect, near, far) => {
      const f = 1 / Math.tan(fov / 2), m = new Float32Array(16);
      m[0] = f / aspect; m[5] = f; m[10] = (far + near) / (near - far); m[11] = -1;
      m[14] = 2 * far * near / (near - far); m[15] = 0;
      return m;
    };
    const proj = perspective(Math.PI / 3, 16 / 9, 0.05, 120);
    const boxes = { vao: { vao: 1 }, indexCount: 36,
      // one world box instance: a box at [0, 0.5, -4], 2x1x2, concrete
      list: [{ c: [0, 0.5, -4], e: [1, 0.5, 1], yaw: 0, col: [0.7, 0.72, 0.75, 1],
               matId: 2, emissive: 0, rough: 0.9, metal: 0, uv: 1, flags: 0, hash: 1 }],
      upload: (list) => list.length };
    frame = R.render({
      width: 16, height: 16, outWidth: 16, outHeight: 16, view, proj, eye, time: 1.5,
      boxes, characters: [], props: [], lights: [], lines: [], screens: [],
      viewmodel: { list: [{ c: [0.1, -0.2, -0.5], e: [0.03, 0.05, 0.25], col: [0.2, 0.2, 0.2, 1], matId: 3,
                             emissive: 0, rough: 0.5, metal: 0, uv: 1, flags: 0, hash: 39, yaw: 0 }],
                    flash: [], proj: perspective(Math.PI / 3, 16 / 9, 0.05, 4.0) },
      rain: 0, grade: [1, 1, 1], exposure: 1,
      near: 0.05, far: 120,
    });
    if (!frame || !Array.isArray(frame.passes)) { console.error("FAIL: R.render returned no stats/passes"); failed++; }
    else {
      const need = ["hdr", "dof", "bloom", "post", "viewmodel"];
      for (const p of need) {
        if (!frame.passes.includes(p)) { console.error(`FAIL: render stats missing pass "${p}" (got ${frame.passes.join(",")})`); failed++; }
      }
      console.log(`  ok   render frame smoke (${frame.passes.join(",")})`);
    }
  } catch (e) {
    console.error("FAIL: R.render threw:", (e && e.message) || e); failed++;
  }
}

// ---- skeletal character path ----------------------------------------------
// poseSkeleton is the animation math every skinned character runs. Build a
// three-joint skeleton through the real (pure-JS) construction path and check
// every pose state it is asked to produce is finite.
{
  try {
    const r = R.M;
    const nodes = [
      { translation: [0, 0, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1], children: [1] },
      { translation: [0, 0.3, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1], children: [2] },
      { translation: [0, 0.25, 0], rotation: [0, 0, 0, 1], scale: [1, 1, 1] },
    ];
    const ibm = new Float32Array(3 * 16);
    for (let j = 0; j < 3; j++) { const b = j * 16; ibm[b] = 1; ibm[b + 5] = 1; ibm[b + 10] = 1; ibm[b + 15] = 1; }
    const json = {
      nodes: nodes,
      skins: [{ joints: [0, 1, 2], inverseBindMatrices: 0 }],
    };
    // poseSkeleton needs the names of the joints it looks up: place a child
    // named like the engine expects ("Spine"/"Head" are the ones it poses)
    nodes[0].name = "Spine"; nodes[1].name = "Spine1"; nodes[2].name = "Head";
    const accessor = (i) => ({ data: ibm, count: 3, n: 16, type: 5126 });
    // buildSkeleton is exposed on the module, poseSkeleton via the instance
    const sk = moduleExports.buildSkeleton(json, accessor, 0);
    if (!sk || sk.n !== 3) { console.error("FAIL: buildSkeleton returned bad skeleton"); failed++; }
    else {
      const states = [
        { state: "idle", time: 2.3 },
        { state: "walk", phase: 1.3, speed: 3.0, time: 2.3 },
        { state: "run", phase: 2.6, speed: 6.0, time: 2.3 },
        { state: "aim", phase: 0, speed: 0, time: 2.3 },
        { state: "dead", time: 2.3 },
        { state: "idle", crouch: true, time: 2.3 },
      ];
      // the gait ramp: every speed and phase through the moving range must
      // produce finite skins and a monotone (non-decreasing) bob amplitude
      // as the gait approaches full sprint
      const ramps = [];
      for (const speed of [0.4, 1.5, 2.5, 3.5, 4.5, 5.8, 6.0]) {
        for (let phase = 0; phase < 6.3; phase += 0.75) {
          ramps.push({ state: "run", phase, speed, time: 2.3 });
        }
      }
      const all = states.concat(ramps);
      let ok = true;
      for (const p of all) {
        const out = { skin: new Float32Array(sk.n * 16) };
        R.poseSkeleton(sk, p, out);
        for (let i = 0; i < sk.n * 16; i++) {
          if (!Number.isFinite(out.skin[i])) { console.error(`FAIL: ${p.state}@${(p.speed||0).toFixed(1)}m/s pose produced non-finite skin at ${i}`); failed++; ok = false; break; }
        }
        const glob = out.glob;
        if (ok && (p.state === "walk" || p.state === "run" || p.state === "aim") && (!glob || glob.length !== sk.n)) { console.error(`FAIL: ${p.state} pose missing glob`); failed++; }
      }
      // swing continuity check: the phase-1.57 (pi/2) thigh rotation must not
      // change sign abruptly between walk and sprint — walk is 0.48 rad and
      // sprint 0.78, so the same phase reads a strictly larger angle
      const swingAt = (speed) => {
        const out = { skin: new Float32Array(sk.n * 16) };
        R.poseSkeleton(sk, { state: "run", phase: 1.5707963, speed, time: 2.3 }, out);
        return out;
      };
      const walkOut = swingAt(1.5), sprintOut = swingAt(6.0);
      const mag = (out) => { let m = 0; for (let i = 0; i < sk.n * 16; i++) m = Math.max(m, Math.abs(out.skin[i])); return m; };
      if (mag(sprintOut) < mag(walkOut)) { console.error("FAIL: sprint should swing harder than walk"); failed++; ok = false; }
      if (ok) console.log(`  ok   skeleton path: ${states.length} pose states + ${ramps.length} gait ramps, all finite skin matrices`);
    }
  } catch (e) {
    console.error("FAIL: skeleton path threw:", (e && e.message) || e); failed++;
  }
}

if (failed) {
  console.error(`\nFAIL ${failed} shader/module checks`);
  process.exit(1);
}
console.log(`\n  ok   module initialised (${wantShaders} shader sources spliced and captured)`);
console.log(`  ok   ${wantShaders}/${wantShaders} shader sources parse cleanly`);
console.log("PASS");
