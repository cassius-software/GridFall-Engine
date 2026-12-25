#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_controls.js - headless gate for the M3 Controls Lab.
//
//  The lab is a JavaScript port of src/input/input_router.hpp. A port that is
//  never compared to the original is a liability, so this gate replays the
//  fixture the C++ binary emitted (content/golden/input_routing.json) through
//  the lab's router and requires every CommandFrame to match within 2e-3.
//
//  It also checks the things a human would check by hand on a device:
//    * every profile resolves and covers all 10 actions
//    * resolution order (VID/PID, Bluetooth variant, unknown-pad fallback)
//    * touch layouts valid on six reference geometries, both hands
//    * a two-thumb gesture produces movement AND fire in the same frame
//    * a pointer cancel never leaves a stuck control
//
//      node tools/ci/check_controls.js viewer/controls_lab.html
// ===========================================================================
"use strict";

const fs = require("fs");
const vm = require("vm");

const file = process.argv[2] || "viewer/controls_lab.html";
const html = fs.readFileSync(file, "utf8");

let failures = 0;
const fail = (msg) => { console.error(`FAIL controls: ${msg}`); failures++; };

// ---- DOM / browser stubs --------------------------------------------------
function makeEl(tag = "div", id = "") {
  const el = {
    tagName: tag.toUpperCase(), id, style: {}, dataset: {}, children: [],
    textContent: "", innerHTML: "", value: "", className: "",
    clientWidth: 360, clientHeight: 320, width: 360, height: 320,
    classList: { add() {}, remove() {}, toggle() {}, contains() { return false; } },
    appendChild(c) { this.children.push(c); return c; },
    remove() {},
    addEventListener() {},
    removeEventListener() {},
    querySelector() { return null; },
    querySelectorAll() { return []; },
    getBoundingClientRect: () => ({ left: 0, top: 0, width: 360, height: 320 }),
    setPointerCapture() {},
    focus() {},
  };
  return el;
}

const els = new Map();
const documentStub = {
  readyState: "complete",
  getElementById(id) { if (!els.has(id)) els.set(id, makeEl("div", id)); return els.get(id); },
  createElement(tag) { return makeEl(tag); },
  querySelectorAll() { return []; },
  addEventListener() {},
  pointerLockElement: null,
};

const windowStub = {
  innerWidth: 1280, innerHeight: 720, devicePixelRatio: 1,
  addEventListener() {},
  removeEventListener() {},
  setInterval() { return 0; },
  clearInterval() {},
  // never actually loop the render tick headlessly - one frame is enough
  requestAnimationFrame() { return 0; },
  cancelAnimationFrame() {},
  requestAnimationFrame() { return 0; },
};

const sandbox = {
  window: windowStub,
  document: documentStub,
  navigator: { userAgent: "node-ci", maxTouchPoints: 0, getGamepads: () => [] },
  console: { log() {}, warn() {}, error: console.error },
  performance: { now: () => 0 },
  setTimeout() { return 0; },
  clearTimeout() {},
  setInterval() { return 0; },
  clearInterval() {},
  // never actually loop the render tick headlessly - one frame is enough
  requestAnimationFrame() { return 0; },
  cancelAnimationFrame() {},
  Math, JSON, Set, Map, Number, String, Array, Object, Boolean, Date,
  Float32Array, Uint8Array, Uint16Array, Uint32Array,
  isFinite, parseFloat, parseInt,
};
sandbox.globalThis = sandbox;
vm.createContext(sandbox);

// ---- boot the lab ---------------------------------------------------------
const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
if (scripts.length === 0) { console.error(`FAIL ${file}: no <script> blocks`); process.exit(1); }
try {
  for (const src of scripts) vm.runInContext(src, sandbox, { filename: "controls_lab.js", timeout: 20000 });
} catch (e) {
  console.error(`FAIL ${file}: the lab threw while booting: ${e.message}\n${e.stack}`);
  process.exit(1);
}

const api = windowStub.__controls || sandbox.__controls;
if (!api) { fail("the lab never exposed window.__controls"); process.exit(1); }

// ---- 1. the data actually got packed --------------------------------------
const profiles = api.profiles || [];
if (profiles.length < 15) fail(`only ${profiles.length} profiles embedded (run pack_viewer.py --controls)`);
const fixtureScenarios = (sandbox.window.__GRIDFALL_ROUTING__ || {}).scenarios || [];
if (fixtureScenarios.length < 5) fail(`routing fixture has ${fixtureScenarios.length} scenarios`);

// ---- 2. every profile covers every action ---------------------------------
const coverage = api.coverage();
for (let i = 0; i < profiles.length; i++) {
  if (coverage[i] !== 0x3FF) fail(`profile ${profiles[i].id} covers 0x${coverage[i].toString(16)} (needs 0x3ff)`);
}

// ---- 3. resolution order --------------------------------------------------
const resolves = [
  [{ vid: 0x054c, pid: 0x0df2, bus: 1, name: "DualSense Edge Wireless Controller" },
   "dualsense-edge-playstation-5"],
  [{ vid: 0x054c, pid: 0x0df2, bus: 2, name: "Wireless Controller" }, "dualsense-edge-playstation-5"],
  [{ vid: 0x045e, pid: 0x0b12, bus: 2, name: "Xbox Wireless Controller" }, "xbox-series"],
  [{ vid: 0x057e, pid: 0x2009, bus: 1, name: "Nintendo Switch Pro Controller" }, "switch-pro"],
  [{ vid: 0x9999, pid: 0x0001, bus: 1, name: "Mystery Pad", standard_mapping: true },
   "generic-standard-gamepad"],
];
for (const [desc, expect] of resolves) {
  const got = api.resolve(desc);
  if (got !== expect) fail(`resolve(${desc.name}) = ${got}, expected ${expect}`);
}

// ---- 4. layouts on real geometries ---------------------------------------
const geoms = [["iPhone SE", 375, 667, [0, 20, 0, 0]], ["iPhone 15", 393, 852, [0, 59, 0, 34]],
               ["landscape", 852, 393, [59, 0, 59, 21]], ["Pixel 8", 412, 915, [0, 24, 0, 16]],
               ["iPad Pro", 1024, 1366, [0, 24, 0, 20]], ["small", 320, 480, [0, 0, 0, 0]]];
let layouts = 0;
for (const [name, w, h, ins] of geoms) {
  for (const lh of [false, true]) {
    const why = api.layoutValid(w, h, ins, lh);
    layouts++;
    if (why !== "ok") fail(`layout ${name} left_handed=${lh}: ${why}`);
  }
}

// ---- 5. the fixture replay (the real cross-language check) ----------------
const st = api.selfTest();
if (st.frames !== fixtureScenarios.reduce((n, s) => n + s.inputs.length, 0)) {
  fail(`self-test compared ${st.frames} frames, fixture has ${
    fixtureScenarios.reduce((n, s) => n + s.inputs.length, 0)}`);
}
if (st.failed !== 0) {
  for (const d of st.details) if (d.bad) fail(`scenario ${d.name}: ${d.first}`);
}

// ---- 6. a two-thumb gesture really moves and fires together --------------
const touchProfile = profiles.find((p) => p.id === "touch-handset");
if (!touchProfile) fail("touch-handset profile missing");
else {
  const router = api.makeRouter(touchProfile);
  const L = api.makeTouchLayout(393, 852, [0, 59, 0, 34], false);
  router.set_layout(L);
  const sx = L.stick_zone.x + L.stick_zone.w / 2;
  const sy = L.stick_zone.y + L.stick_zone.h * 0.7;
  const fire = L.button[0];
  router.poll({ screen_w: 393, screen_h: 852, pointers: [{ id: 1, x: sx, y: sy, phase: 0 }] }, 1 / 60);
  const f = router.poll({ screen_w: 393, screen_h: 852, pointers: [
    { id: 1, x: sx, y: sy - L.stick_radius_px * 1.5, phase: 1 },
    { id: 2, x: fire.x + fire.w / 2, y: fire.y + fire.h / 2, phase: 0 },
  ] }, 1 / 60);
  if (!(f.move_z > 0.8 && f.fire === 1)) {
    fail(`two-thumb gesture gave move_z=${f.move_z.toFixed(2)} fire=${f.fire}`);
  }
  // lifting one finger must not cancel the other's control
  const g = router.poll({ screen_w: 393, screen_h: 852, pointers: [
    { id: 2, x: fire.x + fire.w / 2, y: fire.y + fire.h / 2, phase: 1 },
    { id: 1, x: sx, y: sy, phase: 2 },
  ] }, 1 / 60);
  if (g.fire !== 1) fail("lifting the stick finger cancelled fire");
  const h = router.poll({ screen_w: 393, screen_h: 852, pointers: [
    { id: 2, x: fire.x + fire.w / 2, y: fire.y + fire.h / 2, phase: 2 },
  ] }, 1 / 60);
  if (h.fire !== 0) fail("releasing the fire pointer left fire held");
}

if (failures === 0) {
  console.log(`PASS controls: ${profiles.length} profiles, ${layouts} layouts valid, ` +
              `${st.frames} routing frames match the C++ router, multi-touch + cancel ok`);
}
process.exit(failures === 0 ? 0 : 1);
