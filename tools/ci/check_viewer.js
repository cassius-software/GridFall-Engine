#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_viewer.js - headless smoke test for the replay debugger.
//
//  No browser is available in CI, so this executes the viewer's script inside a
//  node:vm sandbox with a stubbed DOM + canvas, then drives draw() across the
//  whole timeline. It catches the failure modes that actually bite: exceptions
//  while scrubbing, missing HUD elements, undefined trace fields, NaN geometry.
//
//      node tools/ci/check_viewer.js viewer/replay_rainline.html
// ===========================================================================
"use strict";

const fs = require("fs");
const vm = require("vm");

const file = process.argv[2] || "viewer/replay_rainline.html";
const html = fs.readFileSync(file, "utf8");

// ---- extract the script bodies (payload + viewer) -------------------------
const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map(m => m[1]);
if (scripts.length === 0) {
  console.error(`FAIL ${file}: no <script> blocks found`);
  process.exit(1);
}

// ---- stubs ---------------------------------------------------------------
const drawn = { rects: 0, arcs: 0, texts: 0, nan: 0 };
const numberGuard = (v, label) => {
  for (const n of v) if (typeof n === "number" && !Number.isFinite(n)) drawn.nan++;
};

const ctxStub = new Proxy({
  canvas: { width: 960, height: 640 },
  setTransform() {}, clearRect() {}, beginPath() {}, moveTo() {}, lineTo() {},
  stroke() {}, fill() {}, strokeRect() { drawn.rects++; }, fillRect() { drawn.rects++; },
  arc() { drawn.arcs++; }, fillText(t, x, y) { drawn.texts++; numberGuard([x, y], "text"); },
  save() {}, restore() {}, closePath() {}, translate() {}, scale() {}, measureText: () => ({ width: 10 }),
}, {
  get(target, prop) {
    if (prop in target) return target[prop];
    if (typeof prop === "string" && /^(fillStyle|strokeStyle|lineWidth|font|globalAlpha|textAlign|lineCap)$/.test(prop)) {
      return target[prop];
    }
    return () => {};
  },
  set(target, prop, value) {
    if (typeof value === "number") numberGuard([value], String(prop));
    target[prop] = value;
    return true;
  },
});

function makeEl(id) {
  const el = {
    id, style: {}, dataset: {}, textContent: "", innerHTML: "", value: "0",
    clientWidth: 960, clientHeight: 640, width: 960, height: 640,
    children: [], _listeners: {},
    classList: {
      _set: new Set(),
      add(c) { this._set.add(c); }, remove(c) { this._set.delete(c); },
      toggle(c, on) { on ? this._set.add(c) : this._set.delete(c); }, contains(c) { return this._set.has(c); },
    },
    addEventListener(ev, fn) { (this._listeners[ev] ||= []).push(fn); },
    removeEventListener() {},
    getContext() { return ctxStub; },
    parentElement: { getBoundingClientRect: () => ({ width: 960, height: 640, left: 0, top: 0 }) },
    getBoundingClientRect: () => ({ width: 960, height: 640, left: 0, top: 0 }),
    querySelectorAll(sel) {
      if (sel === ".ev") {
        return (this._rows || []).map(r => ({ dataset: r.dataset, addEventListener() {} }));
      }
      if (sel === ".speed") return [];
      if (sel === "#objectives .obj") return this._objRows || [];
      return [];
    },
  };
  return el;
}

const elements = new Map();
const documentStub = {
  getElementById(id) {
    if (!elements.has(id)) elements.set(id, makeEl(id));
    return elements.get(id);
  },
  querySelectorAll(sel) {
    if (sel === ".ev") return [];
    if (sel === ".speed") return [];
    if (sel === "#objectives .obj") return [];
    return [];
  },
  addEventListener() {},
};
const windowStub = {
  __GRIDFALL_TRACE__: undefined,
  devicePixelRatio: 1,
  addEventListener() {},
  requestAnimationFrame() { return 1; },
};

const sandbox = {
  window: windowStub,
  document: documentStub,
  requestAnimationFrame() { return 1; },
  console,
  Math, JSON, Set, Map, Number, String, Array, Object, isFinite, parseFloat, parseInt,
};
sandbox.globalThis = sandbox;

const context = vm.createContext(sandbox);

try {
  for (const src of scripts) vm.runInContext(src, context, { filename: "viewer-script.js", timeout: 20000 });
} catch (e) {
  console.error(`FAIL ${file}: viewer script threw while booting: ${e.message}`);
  process.exit(1);
}

if (typeof context.draw !== "function") {
  console.error("FAIL viewer: draw() is not defined");
  process.exit(1);
}
const trace = sandbox.window.__GRIDFALL_TRACE__;
if (!trace || !Array.isArray(trace.samples) || trace.samples.length === 0) {
  console.error("FAIL viewer: no trace was embedded (run scripts/pack_viewer.py)");
  process.exit(1);
}

// ---- drive every frame through the real scrubber path --------------------
let failures = 0;
const frames = trace.samples.length;
const scrub = documentStub.getElementById("scrub");
const scrubListeners = scrub._listeners.input || [];
if (scrubListeners.length === 0) {
  console.error("FAIL viewer: the timeline scrubber has no input listener");
  failures++;
}
let scrubbed = 0;
try {
  const stride = Math.max(1, Math.floor(frames / 80));
  for (let i = 0; i < frames; i += stride) {
    for (const fn of scrubListeners) fn({ target: { value: String(i) } });
    context.draw();
    scrubbed++;
  }
  for (const fn of scrubListeners) fn({ target: { value: String(frames - 1) } });
  context.draw();
} catch (e) {
  console.error(`FAIL viewer: draw() threw while scrubbing: ${e.message}\n${e.stack}`);
  failures++;
}

if (drawn.nan > 0) { console.error(`FAIL viewer: ${drawn.nan} NaN/Infinity values reached the canvas API`); failures++; }
if (drawn.rects === 0) { console.error("FAIL viewer: no geometry was drawn"); failures++; }
if (drawn.arcs < 7) { console.error(`FAIL viewer: expected >=7 agent/player arcs, drew ${drawn.arcs}`); failures++; }

const check = (id, pattern) => {
  const el = elements.get(id);
  const v = el && el.textContent != null ? String(el.textContent) : "";
  if (!pattern.test(v)) { console.error(`FAIL viewer: #${id} = "${v}" (expected ${pattern})`); failures++; }
};
check("s-tick", /^\d+$/);
check("s-world", /^(1\.00x|0\.20x)$/);
check("s-destroyed", /^\d+$/);
check("s-heat", /[★☆]/);

if (failures === 0) {
  console.log(`PASS viewer: ${frames} samples (${scrubbed} scrubbed), ${drawn.rects} rects, ${drawn.arcs} arcs, ` +
              `${drawn.texts} text runs, no NaN, HUD populated`);
}
process.exit(failures === 0 ? 0 : 1);
