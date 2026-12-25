#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_levels.js - the level runtime + Level 1 tutorial gate (headless).
//
//  Boots the packed studio (viewer/grided_studio.html) in a Node vm, the same way
//  check_studio.js does, and then:
//
//    1. runtime     loads Level 1 "Recess Rush" through __studio.level and checks
//                   the swap: boxes, spawn, kit, guards, vehicles, and that Rainline
//                   comes back intact (the scene every other gate is written for).
//    2. parity      the 4 m grid that replaces the studio's linear scans answers
//                   boxOverlapAt / groundHeight / rayWorld exactly like a brute
//                   force over the same solid boxes (thousands of random probes).
//    3. mechanics   stealth (light, cone, crouch, the visor lamp), the silent
//                   takedown from behind, armour plates, the structural collapse
//                   with crushing, the fire shutter's crush, locked weapons, the
//                   replay swap, and the director: recess clock, detention, the
//                   bell, PA captions, the notebook, the adaptive key hints.
//    4. playthrough a bot plays Level 1 from detention to the report card with the
//                   studio's own movement code: it steers along waypoints exported
//                   by the level checker (tools/levels/build_m0.py --paths), and every
//                   lesson has to be done for real (shoot the wall, drop the
//                   mezzanine, Venom under the shutter, wait for the bell, blow the
//                   exit gate). God mode is on: this part tests the level, not aim.
//
//      python3 tools/levels/build_m0.py --paths build/m0_paths.json
//      node tools/ci/check_levels.js viewer/grided_studio.html build/m0_paths.json
// ===========================================================================
"use strict";

const fs = require("fs");
const vm = require("vm");

const file = process.argv[2] || "viewer/grided_studio.html";
const pathsFile = process.argv[3] || "build/m0_paths.json";
const html = fs.readFileSync(file, "utf8");

let failures = 0;
const fail = (msg) => { console.error(`FAIL ${msg}`); failures++; };
const pass = (msg) => console.log(`  ok   ${msg}`);
const check = (cond, okMsg, failMsg) => (cond ? pass(okMsg) : fail(failMsg || okMsg));

// ---- minimal browser: a permissive WebGL2 stub, a recording 2D context ----------------------
const glStub = new Proxy({}, {
  get(_t, prop) {
    if (typeof prop !== "string") return undefined;
    if (/^[A-Z0-9_]+$/.test(prop)) return 9000;
    switch (prop) {
      case "getExtension": return (n) => (/^(EXT_color_buffer_float|OES_texture_float_linear)$/.test(n) ? { name: n } : null);
      case "createShader": case "createProgram": case "createBuffer": case "createVertexArray":
      case "createTexture": case "createFramebuffer": case "createRenderbuffer": return () => ({});
      case "getShaderParameter": case "getProgramParameter": return () => true;
      case "getShaderInfoLog": case "getProgramInfoLog": return () => "";
      case "checkFramebufferStatus": return () => 36053;
      case "getUniformLocation": return () => ({});
      case "getAttribLocation": return () => 0;
      case "getParameter": return () => 16;
      case "getError": return () => 0;
      case "isContextLost": return () => false;
      default: return () => {};
    }
  },
});
const hudText = [];
const ctx2d = new Proxy({ canvas: { width: 1280, height: 720 } }, {
  get(t, prop) {
    if (prop in t) return t[prop];
    if (typeof prop !== "string") return undefined;
    if (prop === "createRadialGradient" || prop === "createLinearGradient") return () => ({ addColorStop() {} });
    if (prop === "measureText") return (s) => ({ width: String(s).length * 8 });
    if (prop === "fillText") return (s) => { hudText.push(String(s)); };
    return () => {};
  },
  set(t, prop, v) { t[prop] = v; return true; },
});
const elements = new Map();
function makeEl(tag, id) {
  const el = {
    tagName: (tag || "div").toUpperCase(), id: id || "", style: {}, dataset: {}, textContent: "", innerHTML: "",
    value: "0", className: "", children: [], width: 1280, height: 720, clientWidth: 1280, clientHeight: 720,
    _l: {}, appendChild(c) { this.children.push(c); return c; },
    addEventListener(type, fn) { (this._l[type] = this._l[type] || []).push(fn); }, removeEventListener() {},
    getContext(kind) { return kind === "2d" ? ctx2d : glStub; },
    getBoundingClientRect: () => ({ width: 1280, height: 720, left: 0, top: 0 }),
    querySelectorAll: () => [], insertBefore() {}, requestPointerLock() {}, setAttribute() {},
  };
  const names = () => el.className.split(/\s+/).filter(Boolean);
  el.classList = {
    add(...c) { const n = names(); for (const x of c) if (!n.includes(x)) n.push(x); el.className = n.join(" "); },
    remove(...c) { el.className = names().filter((x) => !c.includes(x)).join(" "); },
    toggle(c, f) { const on = f === undefined ? !names().includes(c) : !!f; if (on) this.add(c); else this.remove(c); return on; },
    contains(c) { return names().includes(c); },
  };
  return el;
}
const winListeners = {};
const sandbox = {
  window: {
    innerWidth: 1280, innerHeight: 720, devicePixelRatio: 1,
    addEventListener(type, fn) { (winListeners[type] = winListeners[type] || []).push(fn); },
  },
  document: {
    getElementById(id) { if (!elements.has(id)) elements.set(id, makeEl("div", id)); return elements.get(id); },
    createElement(t) { return makeEl(t); }, querySelectorAll: () => [], addEventListener() {}, pointerLockElement: null,
  },
  navigator: { getGamepads: () => [] },
  performance: { now: () => 1234.5 },
  console, Math, JSON, Set, Map, Number, String, Array, Object, Boolean, Symbol, Error, RegExp, Promise,
  Float32Array, Float64Array, Uint8Array, Uint16Array, Uint32Array, Int32Array, DataView, TextEncoder, TextDecoder,
  FileReader: function FileReader() {}, isFinite, parseFloat, parseInt,
  atob: (b) => Buffer.from(b, "base64").toString("binary"),
};
sandbox.globalThis = sandbox;
const context = vm.createContext(sandbox);
const run = (src) => vm.runInContext(src, context);

const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
try {
  for (const src of scripts) vm.runInContext(src, context, { filename: "studio.js", timeout: 30000 });
} catch (e) {
  console.error(`FAIL the studio threw while booting: ${e.message}\n${e.stack}`);
  process.exit(1);
}
const W = sandbox.window;
const st = W.__studio;
if (!st || !st.level) { console.error("FAIL no __studio.level: is gridfall_level.js packed? (<!--__GRIDFALL_LEVEL__--> marker)"); process.exit(1); }
const lv = st.level, tu = st.tutorial, LV = lv.runtime, LIVE = st.live;
const levels = W.__GRIDFALL_LEVELS__;
const rec = levels.levels.find((l) => l.id === "recess_rush");
const tick = (sec, keys) => st.simulate(sec, keys || {});
const setKeys = (k) => { for (const n of ["w", "a", "s", "d", "c", "shift", " "]) LIVE.input.keys[n] = !!(k && k[n]); };
const P = () => LIVE.player;
const box = (name) => lv.box(name);
const agent = (name) => lv.agent(name);
const dist2 = (a, b) => Math.hypot(a[0] - b[0], a[2] - b[2]);
const key = (k) => { for (const fn of winListeners.keydown || []) fn({ key: k, code: k, repeat: false, preventDefault() {} }); };

// the slab test, written out independently of the studio's rayBoxT
function rayBoxT(o, d, b, maxT) {
  let t0 = 0, t1 = maxT;
  for (let i = 0; i < 3; i++) {
    if (Math.abs(d[i]) < 1e-8) { if (o[i] < b.min[i] || o[i] > b.max[i]) return -1; continue; }
    let a = (b.min[i] - o[i]) / d[i], c = (b.max[i] - o[i]) / d[i];
    if (a > c) { const t = a; a = c; c = t; }
    if (a > t0) t0 = a;
    if (c < t1) t1 = c;
    if (t0 > t1) return -1;
  }
  return t0;
}

// ===========================================================================
//  1. runtime: the swap in and out
// ===========================================================================
console.log("level runtime");
const rainBoxes = st.state.boxRecords.length;
check(lv.id() === "rainline", `headless boot stays on Rainline (${rainBoxes} boxes, ${LIVE.vehicles.length} vehicles)`,
  `headless boot loaded ${lv.id()} - the existing gates expect Rainline`);
check(lv.list().includes("recess_rush") && !!rec, `level registry: ${lv.list().join(", ")}`);
check(lv.load("recess_rush") === "recess_rush", "load('recess_rush')");
check(st.state.boxRecords.length === rec.boxes.length,
  `Level 1 world swapped in: ${st.state.boxRecords.length} boxes (Rainline had ${rainBoxes})`,
  `box count ${st.state.boxRecords.length} != ${rec.boxes.length}`);
check(st.state.boxRecords.every((b, i) => b.id === i && Number.isInteger(b.id)), "box ids are numeric and dense (the audio world indexes rows by id)");
check(dist2(P().pos, rec.spawn) < 0.01 && Math.abs(P().yaw - rec.studio.spawn_yaw) < 1e-6, `Kira spawns in detention at ${rec.spawn.join(", ")}`);
check(LIVE.weapons.left.id === "9mm-suppressed" && LIVE.weapons.right.id === "cqc-blade",
  "kit: suppressed 9 mm left, CQC blade right (the 12 ga is found later)", `kit ${LIVE.weapons.left.id} / ${LIVE.weapons.right.id}`);
check(LIVE.agents.length === rec.agents.length && LIVE.agents.every((a) => Number.isFinite(a.pos[1])),
  `${LIVE.agents.length} guards on their posts (C++ roster + studio-only roles)`);
const fleet = LIVE.vehicles.map((v) => v.spec.name);
check(fleet.length >= 4 && fleet.includes("TANK") && fleet.includes("APACHE"),
  `${fleet.length} vehicles parked: ${fleet.join(", ")} (types this build lacks are skipped)`);
check(LV.lights.length > 50, `${LV.lights.length} light panels feed stealth`);
check(run("LANTERNS.length") === 0 && !st.state.mirrorOn && !st.state.cctvOn, "Rainline's lanterns, mirror and CCTV stay in Rainline");
tick(1.0);
check(Math.abs(P().pos[1]) < 0.01 && !P().dead, "standing still for a second: on the floor, alive");

// ===========================================================================
//  2. parity: grid queries == brute force over the same solid boxes
// ===========================================================================
console.log("grid parity");
{
  const solids = st.state.boxRecords.filter((b) => (b.flags & 1) && !LIVE.destroyed.has(b.id));
  let s = 12345;
  const rnd = () => { s = (s * 1103515245 + 12345) & 0x7fffffff; return s / 0x7fffffff; };
  const bnd = rec.bounds;
  let bad = 0, hits = 0;
  for (let i = 0; i < 4000; i++) {
    const x = bnd[0] + rnd() * (bnd[1] - bnd[0]), z = bnd[2] + rnd() * (bnd[3] - bnd[2]), y = -4.5 + rnd() * 10;
    const g = run(`boxOverlapAt(${x}, ${y}, ${z}, 0.34, 1.8)`);
    const b = solids.some((q) => x + 0.34 > q.min[0] && x - 0.34 < q.max[0] && y + 1.8 > q.min[1] && y < q.max[1] && z + 0.34 > q.min[2] && z - 0.34 < q.max[2]);
    if (!!g !== b) bad++;
    if (b) hits++;
    const gh = run(`groundHeight(${x}, ${z}, 0.34, ${y})`);
    let bh = -Infinity;
    for (const q of solids) if (!(x + 0.34 <= q.min[0] || x - 0.34 >= q.max[0] || z + 0.34 <= q.min[2] || z - 0.34 >= q.max[2]) && q.max[1] <= y + 0.44 && q.max[1] > bh) bh = q.max[1];
    if (bh === -Infinity) bh = -8;
    if (Math.abs(gh - bh) > 1e-9) bad++;
  }
  check(bad === 0, `boxOverlapAt + groundHeight: 4000 random probes match brute force (${hits} overlaps)`, `${bad} grid/brute-force mismatches`);
  let rbad = 0;
  for (let i = 0; i < 1500; i++) {
    const o = [bnd[0] + rnd() * (bnd[1] - bnd[0]), -3 + rnd() * 8, bnd[2] + rnd() * (bnd[3] - bnd[2])];
    let d = [rnd() - 0.5, (rnd() - 0.5) * 0.6, rnd() - 0.5];
    const l = Math.hypot(d[0], d[1], d[2]); d = d.map((v) => v / l);
    const g = run(`rayWorld([${o}], [${d}], 60)`);
    let bt = 60, bb = null;
    for (const q of solids) {
      if (q.seethrough) continue;
      const t = rayBoxT(o, d, q, bt);
      if (t >= 0 && t < bt) { bt = t; bb = q; }
    }
    if ((g ? g.box.id : -1) !== (bb ? bb.id : -1) || (g && Math.abs(g.t - bt) > 1e-6)) rbad++;
  }
  check(rbad === 0, "rayWorld: 1500 random rays hit the same box at the same distance as brute force", `${rbad} ray mismatches`);
}

// ===========================================================================
//  3. mechanics
// ===========================================================================
console.log("mechanics");
// --- stealth: light, cone, crouch, the visor lamp ---
{
  lv.load("recess_rush");
  const g = agent("lib_guard");
  const gi = LIVE.agents.indexOf(g);
  const put = (x, y, z, crouch) => { st.teleport(x, y, z); P().crouch = !!crouch; P().vel = [0, 0, 0]; };
  g.yaw = Math.PI / 2;                                  // facing +x, down the library
  LIVE.headlamp = false;
  put(g.pos[0] + 6, g.pos[1], g.pos[2], false);
  const front = lv.visibility(gi);
  put(g.pos[0] + 6, g.pos[1], g.pos[2], true);
  const frontCrouch = lv.visibility(gi);
  put(g.pos[0] - 3, g.pos[1], g.pos[2], false);
  const behind = lv.visibility(gi);
  LIVE.headlamp = true;
  put(g.pos[0] + 6, g.pos[1], g.pos[2], true);
  const lamp = lv.visibility(gi);
  LIVE.headlamp = false;
  check(front > 0.3 && frontCrouch < front && behind === 0 && lamp > frontCrouch,
    `stealth: in front ${front.toFixed(2)}, crouched ${frontCrouch.toFixed(2)}, behind ${behind.toFixed(2)}, crouched with the lamp on ${lamp.toFixed(2)}`,
    `visibility front ${front} crouch ${frontCrouch} behind ${behind} lamp ${lamp}`);
  // dark vs lit at the same range: the basement guard's corridor vs a lit classroom
  const b = agent("boiler_guard"), bi = LIVE.agents.indexOf(b);
  b.yaw = Math.atan2(0, 1); b.flashlight = false;
  put(b.pos[0], b.pos[1], b.pos[2] + 10, true);
  const dark = lv.visibility(bi);
  check(dark < 0.15, `stealth: crouched 10 m from a guard in the dark boiler room is unseen (${dark.toFixed(2)})`, `dark visibility ${dark}`);
}
// --- the silent takedown from behind ---
{
  lv.load("recess_rush");
  const g = agent("window_guard");
  st.teleport(g.pos[0], g.pos[1], g.pos[2] - 1.2);
  P().yaw = 0;
  tick(1 / 60);
  const heat0 = LIVE.heat;
  const prompt = lv.state().prompt;
  lv.interact();
  check(g.dead && g.takedown && LIVE.heat === heat0 && prompt === "takedown",
    `silent takedown from behind: prompt "${prompt}", guard down, heat unchanged (${heat0})`, `takedown: dead=${g.dead} prompt=${prompt} heat ${heat0}->${LIVE.heat}`);
  const h = agent("hall_guard");
  st.teleport(h.pos[0], h.pos[1], h.pos[2] + 1.2);
  h.yaw = 0; h.state = "patrol"; h.alert = 0;
  tick(1 / 60);
  check(lv.state().prompt !== "takedown", "no takedown prompt in front of a guard");
}
// --- armour plates: small arms barely scratch, the 12 ga strips them ---
{
  lv.load("recess_rush");
  const m = agent("hall_monitor");
  const W = st.weapons;
  run("damageAgent")(m, 34, [1, 0, 0], W["9mm-suppressed"]);
  const afterPistol = m.hp;
  for (let i = 0; i < 4; i++) run("damageAgent")(m, 24 * 9, [1, 0, 0], W["12ga-breacher"]);
  check(afterPistol > m.maxHp - 10 && m.armor === 0 && m.hp < afterPistol,
    `armour: a 9 mm hit does ${(m.maxHp - afterPistol).toFixed(1)} hp, four 12 ga blasts strip the plates (hp ${m.hp.toFixed(0)}/${m.maxHp})`,
    `armour pistol ${m.maxHp - afterPistol} armor ${m.armor} hp ${m.hp}`);
}
// --- collapse: two posts out, the mezzanine falls with the guards on it ---
{
  lv.load("recess_rush");
  const before = st.state.boxRecords.length;
  for (const n of ["mezz_col_a", "mezz_col_b"]) run("destroyBox")(box(n));
  const deck = box("mezz_deck"), rail = box("mezz_rail");
  const ga = agent("mezz_guard_a"), gb = agent("mezz_guard_b");
  const rub = st.state.boxRecords.slice(before);
  check(LIVE.destroyed.has(deck.id) && LIVE.destroyed.has(rail.id) && ga.dead && gb.dead && rub.length === 1 && rub[0].max[1] <= 0.31,
    `collapse: 2 of 3 posts gone -> deck + rail fall, ${[ga, gb].filter((a) => a.dead).length} guards crushed, rubble ${rub.length ? rub[0].max[1].toFixed(2) : "-"} m high`,
    `collapse deck=${LIVE.destroyed.has(deck.id)} rail=${LIVE.destroyed.has(rail.id)} guards ${ga.dead}/${gb.dead} rubble ${rub.length}`);
  check(run("boxOverlapAt(9.4, 0.05, -10.5, 0.34, 1.8)") !== null && run("groundHeight(9.4, -10.5, 0.34, 0.2)") > 0.25,
    "the rubble is solid ground (grid updated)");
  lv.load("recess_rush");
  check(st.state.boxRecords.length === before && !LIVE.destroyed.has(box("mezz_deck").id), "a reload clears the rubble and rebuilds the deck");
}
// --- armoured boxes: the exit gate shrugs off bullets, not explosives ---
{
  lv.load("recess_rush");
  const g = box("exam_gate");
  for (let i = 0; i < 20; i++) run("damageBox")(g, 9999, g.c, [0, 0, -1]);
  const bullets = LIVE.destroyed.has(g.id);
  run("explode")([g.c[0], g.c[1], g.min[2] - 0.2], { radius: 5.5, dmg: 260, wall: 900 });
  run("explode")([g.c[0], g.c[1], g.min[2] - 0.2], { radius: 5.5, dmg: 260, wall: 900 });
  run("explode")([g.c[0], g.c[1], g.min[2] - 0.2], { radius: 5.5, dmg: 260, wall: 900 });
  check(!bullets && LIVE.destroyed.has(g.id), "armoured exit gate: bullets do nothing, three 120 mm shells blow it", `gate bullets=${bullets} shells=${LIVE.destroyed.has(g.id)}`);
}
// --- the fire shutter crushes and shoves ---
{
  lv.load("recess_rush");
  const sh = LV.active.shutters[0];
  const z = (sh.base[0][2] + sh.base[1][2]) / 2;
  let crushed = false;
  LV.on("crushed", () => { crushed = true; });
  st.teleport(sh.base[0][0] + 1.3, -4, z);
  run("DEV.god = false");
  const hp0 = P().hp;
  tick(1.2);
  check(crushed && P().hp < hp0 && (P().pos[2] < sh.base[0][2] || P().pos[2] > sh.base[1][2]),
    `fire shutter: standing under it gets you shoved out and hurt (hp ${hp0} -> ${P().hp})`, `shutter crushed=${crushed} hp ${P().hp} z ${P().pos[2]}`);
}
// --- locked weapons stay locked until found ---
{
  lv.load("recess_rush");
  st.setWeapon("right", "12ga-breacher");
  tick(2 / 60);
  check(LIVE.weapons.right.id === "cqc-blade", "the 12 ga is locked until Winters File 02 is picked up", `right hand ${LIVE.weapons.right.id}`);
  const f = rec.intel[0];
  st.teleport(f.pos[0], f.pos[1], f.pos[2]);
  tick(2 / 60);
  check(LIVE.weapons.right.id === "12ga-breacher" && lv.state().pickups.find((p) => p.id === "file_2").taken,
    "walking over File 02 hands her the 12 ga");
}
// --- replay mode shows Rainline; live mode brings the level back ---
{
  lv.load("recess_rush");
  st.setLiveMode(false);
  const inReplay = st.state.boxRecords.length;
  st.setLiveMode(true);
  check(inReplay === rainBoxes && st.state.boxRecords.length === rec.boxes.length && lv.id() === "recess_rush",
    "replay mode swaps Rainline's world in, PLAY LIVE swaps the level back");
}
// --- the director ---
console.log("tutorial director");
{
  lv.load("recess_rush");
  const s0 = tu.state();
  check(s0.active && s0.clock === rec.studio.recess_seconds && !s0.bell, `recess clock armed at ${s0.clock} s, bell not rung`);
  tick(2);
  const s1 = tu.state();
  check(s1.clock < s0.clock && s1.caption && /RECESS/.test(s1.caption), `clock runs (${s1.clock.toFixed(1)} s) and the PA speaks: "${s1.caption}"`);
  run("DEV.god = false");
  P().hp = 0; tick(1 / 60);
  const s2 = tu.state();
  check(s2.deaths === 1 && s2.clock < s1.clock - 29, `detention costs 30 s of recess (clock ${s2.clock.toFixed(1)})`);
  hudText.length = 0; run("drawLiveHud()");
  check(hudText.some((t) => t === "DETENTION"), "the detention chalkboard is drawn while she is down");
  tick(5);
  check(!P().dead && dist2(P().pos, rec.spawn) < 0.5, "back to class at the last checkpoint");
  // the notebook: the first WHY is on the detention chalkboard, right in front of her
  hudText.length = 0; run("drawLiveHud()");
  const s3 = tu.state();
  check(s3.whys.includes(1), `WHY #1 goes in the notebook once she has seen it (${s3.whys.join(",") || "none"})`);
  key("Tab");
  const nb = tu.state().notebook && LIVE.paused;
  hudText.length = 0; run("drawLiveHud()");
  check(nb && hudText.some((t) => /THE 5 WHYS/.test(t)), "Tab opens the notebook (the world pauses)");
  key("Tab");
  check(!tu.state().notebook && !LIVE.paused, "Tab closes it");
  // adaptive hint: stand in the crawl spot without crouching -> the C key shows up on the doodle
  const crawl = rec.volumes.find((v) => v.id === "v_crawl");
  st.teleport(crawl.center[0] - 1.2, 0, 0);
  setKeys({});
  tick(7.5);
  const hd = tu.state().hints.duck;
  check(hd && !hd.done && hd.stuck > 6, `adaptive hint: ${hd ? hd.stuck.toFixed(1) : "?"} s at the low slab without crouching shows the C key`);
  setKeys({ c: true }); tick(0.2); setKeys({});
  check(tu.state().hints.duck.done, "crouching once earns the doodle its gold star");
  // the bell rings early when she reaches the yard
  const yard = rec.volumes.find((v) => v.id === "recess_yard");
  st.teleport(yard.center[0], yard.center[1], yard.center[2]);
  tick(0.2);
  const s4 = tu.state();
  check(s4.bell && !s4.late && s4.exam && s4.exam.q.length === 10, "reaching the yard rings the bell early and hands out the 10-question pop quiz");
  tick(2.5);
  const gate = LV.active.studio.gates[0];
  check(gate.open >= 1 && gate.rec.min[0] < gate.base[0][0] - 5.9, "the recess gate slides open");
  run("DEV.god = true");
}

// ===========================================================================
//  4. playthrough
// ===========================================================================
console.log("playthrough (bot, god mode)");
if (!fs.existsSync(pathsFile)) {
  fail(`no bot paths at ${pathsFile} (python3 tools/levels/build_m0.py --paths ${pathsFile})`);
} else {
  const plan = JSON.parse(fs.readFileSync(pathsFile, "utf8"));
  lv.load("recess_rush");
  run("DEV.god = true");
  LIVE.headlamp = false;
  let simT = 0, stuckAt = null;
  const step = (n) => { st.simulate(n / 60); simT += n / 60; };
  const face = (target) => {
    const e = run("eyePos()");
    const dx = target[0] - e[0], dy = target[1] - e[1], dz = target[2] - e[2];
    st.aim(Math.atan2(dx, dz), Math.atan2(dy, Math.hypot(dx, dz)));
  };
  // steer to one waypoint; `air` means it is reached by a run-off or a jump from the previous one
  function goTo(wp, prev, isLast) {
    const tol = isLast ? 0.3 : 0.15;
    if (wp.air) {
      // a running jump needs a run-up now that the player has momentum (sprint
      // 6.3 m/s at 7 m/s^2 takes about 2.8 m): back off along the jump line,
      // sprint through the take-off point and jump there
      const dir = wp.air.dir >= 0 ? wp.air.dir * Math.PI / 4
        : Math.atan2(wp.p[0] - (prev ? prev.p[0] : P().pos[0]), wp.p[2] - (prev ? prev.p[2] : P().pos[2]));
      const fx = Math.sin(dir), fz = Math.cos(dir);
      if (prev) {
        let lined = false;
        for (const back of [3.0, 1.5, 0]) {
          const p0 = [prev.p[0] - fx * back, prev.p[1], prev.p[2] - fz * back];
          if (goTo({ p: p0, crouch: prev.crouch, air: null }, null, true)) { lined = true; break; }
        }
        if (!lined) return false;
      }
      st.aim(dir, -0.05);
      setKeys({ w: true, shift: true });
      let air = false, jumped = !(wp.air.vy > 0), jumpAt = -1;
      for (let i = 0; i < 240; i++) {
        if (!jumped && prev) {
          const along = (P().pos[0] - prev.p[0]) * fx + (P().pos[2] - prev.p[2]) * fz;
          if (along >= -0.05) { LIVE.input.keys[" "] = true; jumped = true; jumpAt = i; }
        }
        step(1);
        if (jumpAt >= 0 && i === jumpAt + 2) LIVE.input.keys[" "] = false;
        if (!P().grounded) air = true;
        if (air && P().grounded) break;
        if (!air && jumped && i > jumpAt + 40) break; // walked off a step without leaving the ground
      }
      setKeys({});
    }
    let best = Infinity, since = 0;
    for (let i = 0; i < 60 * 25; i++) {
      if (tu.state().report) { setKeys({}); return true; }      // she walked into the dismissal: class is over
      const d = Math.hypot(wp.p[0] - P().pos[0], wp.p[2] - P().pos[2]);
      if (d < tol && Math.abs(wp.p[1] - P().pos[1]) < 0.6) { setKeys({}); return true; }
      if (d < best - 0.05) { best = d; since = 0; } else if (++since > 60 * 4) break;
      st.aim(Math.atan2(wp.p[0] - P().pos[0], wp.p[2] - P().pos[2]), -0.05);
      // the player has momentum (accel / brake in LIVE_RULES): let go of W once the
      // stopping distance reaches the waypoint, or she slides past it - off the
      // end of a bleacher row, for one
      const vel = P().vel || [0, 0, 0], v = Math.hypot(vel[0], vel[2]);
      const stop = v * v / (2 * ((st.rules && st.rules.brake) || 7.8));
      const push = d > stop + tol * 0.5;
      setKeys({ w: push, shift: push && d > 1.2 + stop && !wp.crouch && !(prev && prev.crouch), c: wp.crouch || (prev && prev.crouch && d > 0.3) });
      step(1);
    }
    setKeys({});
    stuckAt = { wp: wp.p, at: P().pos.map((v) => +v.toFixed(2)), dead: P().dead };
    return false;
  }
  function walk(points) {
    for (let i = 1; i < points.length; i++) if (!goTo(points[i], points[i - 1], i === points.length - 1)) return false;
    return true;
  }
  // a 40 mm round arms only after 14 m of flight (inside that it is a dud), so
  // back off to stand-off range first: straight back from the target, or else
  // back along the way she came
  function standOff(b, stage) {
    const want = 15.5, p = P().pos, dx = p[0] - b.c[0], dz = p[2] - b.c[2], d = Math.hypot(dx, dz);
    if (d >= want) return true;
    const k = want / Math.max(d, 1e-3);
    if (goTo({ p: [b.c[0] + dx * k, p[1], b.c[2] + dz * k], crouch: false, air: null }, null, true)) return true;
    const back = (stage && stage.approach || []).slice().reverse();
    for (const q of back) {
      if (!goTo({ p: q.p, crouch: q.crouch, air: null }, null, true)) return false;
      if (Math.hypot(P().pos[0] - b.c[0], P().pos[2] - b.c[2]) >= want) return true;
    }
    return false;
  }
  function shoot(a, stage) {
    if (a.weapon) { st.setWeapon("right", a.weapon); step(1); }
    for (const name of a.boxes) {
      const b = box(name);
      if (a.weapon === "40mm-gl") standOff(b, stage);
      for (let shot = 0; shot < 40 && !LIVE.destroyed.has(b.id); shot++) {
        face(b.c);
        st.fire(a.side);
        step(10);
        const slot = a.side === "r" ? LIVE.weapons.right : LIVE.weapons.left;
        while (slot.reload > 0 || slot.cooldown > 0) step(5);
      }
      if (a.until && LIVE.destroyed.has(box(a.until).id)) break;
    }
    const target = a.until || a.boxes[a.boxes.length - 1];
    return LIVE.destroyed.has(box(target).id);
  }
  const events = [];
  for (const k of ["takedown", "collapse", "pickup", "gate_open", "shutter_pass", "report", "checkpoint"]) LV.on(k, (x) => events.push(k));
  for (const s of plan.stages) {
    let ok = true, note = "";
    if (s.approach.length && !walk(s.approach)) { ok = false; note = "approach"; }
    if (ok && s.action) {
      const a = s.action;
      if (a.kind === "shoot") { ok = shoot(a, s); note = ok ? `shot through ${a.until || a.boxes.join("+")}` : `could not destroy ${a.boxes.join("+")}`; }
      else if (a.kind === "venom_shutter") {
        const sh = LV.active.shutters[0];
        st.venom(); LIVE.venom.held = true;
        let prevF = 1;
        for (let i = 0; i < 600 && !(prevF === 0 && sh.f > 0); i++) { prevF = sh.f; step(1); }
        note = "Venom, timed the shutter";
      } else if (a.kind === "gate") {
        const gt = LV.active.studio.gates.find((g) => g.box === a.box);
        for (let i = 0; i < 600 && gt.open < 1; i++) step(1);
        ok = gt.open >= 1; note = ok ? "waited for the bell, gate open" : "the recess gate never opened";
      }
    }
    if (ok && !walk(s.path)) { ok = false; note = "path"; }
    if (s.action && s.action.kind === "venom_shutter") { LIVE.venom.held = false; ok = ok && LV.active.shutters[0].passed; if (!LV.active.shutters[0].passed) note = "never got under the shutter"; }
    if (ok && s.after) {
      const a = s.after;
      if (a.kind === "takedown") {
        const g = agent(a.agent);
        if (!g.dead && g.state === "patrol" && g.alert < 0.6) {
          // creep up to arm's length behind him, crouched, then take him down
          const bx = g.pos[0] - Math.sin(g.yaw) * 1.0, bz = g.pos[2] - Math.cos(g.yaw) * 1.0;
          goTo({ p: [bx, g.pos[1], bz], crouch: true, air: null }, null, true);
          st.aim(g.yaw, -0.05); step(1);
          lv.interact(); ok = g.dead && g.takedown; note = ok ? "crept up behind him: silent takedown" : `takedown failed (${lv.state().prompt || "no prompt"})`;
        }
        else note = g.dead ? "guard already down" : "guard was alerted (god-mode bot is loud), takedown skipped";
      } else if (a.kind === "interact") {
        lv.interact(); step(1);
        const p = lv.state().pickups.find((x) => x.id === a.pickup);
        ok = !!(p && p.taken); note = ok ? `picked up ${a.pickup}` : `could not pick up ${a.pickup}`;
      } else if (a.kind === "kit") {
        ok = lv.state().kit.includes(a.has); note = ok ? `kit now has ${a.has}` : `kit lacks ${a.has}`;
      }
    }
    const where = P().pos.map((v) => v.toFixed(1)).join(", ");
    if (ok) pass(`${s.name}${note ? " - " + note : ""}  (t=${simT.toFixed(0)} s, at ${where})`);
    else { fail(`bot stuck at '${s.name}' (${note}) ${JSON.stringify(stuckAt)}`); break; }
  }
  const T = tu.state();
  if (failures === 0) {
    check(!!T.report, `report card at the gate: ${T.report ? T.report.score + "/10, " + T.report.grade : "none"} (deaths ${T.deaths}, whys ${T.whys.length}/5, recess ${T.late ? "late" : "on time"})`);
    check(LIVE.paused, "the report card pauses the world");
    tu.continueOn();
    check(lv.id() === "rainline" && st.state.boxRecords.length === rainBoxes && !LIVE.paused, "ENTER continues to Rainline with its world intact");
  }
}

if (failures) { console.error(`FAIL levels: ${failures} check(s) failed`); process.exit(1); }
console.log("PASS levels: Level 1 loads, its grid matches brute force, every mechanic works, and a bot finishes it");
