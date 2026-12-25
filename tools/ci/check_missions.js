#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_missions.js - the campaign mission director gate (headless).
//
//  Boots the packed studio in a Node vm (the harness check_levels.js uses) and
//  drives viewer/shared/gridfall_mission.js through every packed non-tutorial
//  level (the campaign missions m2..m5 that tools/levels/build_mN.py rebuilds):
//
//    global     Rainline and Level 1 never see the director (no sheet, no HUD,
//               the tutorial still runs Level 1); M opens the level select from
//               any level, lists Level 1, Rainline and every campaign level, and
//               loads the pick; a second boot with #level=<id> starts a campaign
//               level straight into its briefing
//    per level  loader (boxes, dense ids, grid, spawn, roster) and then:
//      sheet    the objectives in `requires` order, done for real where it is
//               cheap: Kira walks (teleports) into volumes (max_heat: blocked while
//               too hot, done once cool), holds E in interact volumes, members are
//               destroyed, Winters Files walked over, survive timers run out,
//               targets shot (RAPTOR: 40 mm strips the plates first) or bladed from
//               behind; death mid-mission respawns at the checkpoint with a reason
//               and the sheet intact; the complete card (time, kills, alarms, heat,
//               files, grade) pauses the world and ENTER chains to studio.next_level
//      traps    each trap on a fresh load, triggered the way the mission would
//               (alarm: a guard calls it in; intel: a file is taken; boss_alert:
//               the boss is hit; boss_dead: he dies; volume: she walks in) and its
//               effect checked: squads at the portal, the lockdown box closing, the
//               rigged blast (structure, Kira, guards), the sheriff's arrest ending
//      bosses   PHANTOM camouflage / reveal on hit / Venom reveal / ambush blade /
//               counter; RAPTOR rounds at 10 %, counter, blast strip, Venom
//               finisher, collapse strip; WINTERS gunfire floor, frontal counter,
//               shadow-flank kill
//      factions a Delta squad and a Grid guard in sight of each other trade fire
//      retry    T on the card reloads the level into its briefing
//      bot      if build/<mN>_paths.json, build/<level_id>_paths.json or a builder's
//               build/agent_mN/mN_paths.json exists (tools/levels/build_mN.py --paths;
//               --paths-dir=DIR looks there first), a bot plays the level with the
//               studio's movement code like check_levels.js does, and the sheet has
//               to be done at the end
//
//  Campaign YAMLs without a `studio:` section yet (the greybox m2..m5) are still
//  checked: their records are built with scripts/pack_viewer.py's own level_json and
//  a minimal synthesized studio section (title, next_level) and injected into the
//  vm before the level runtime starts (--packed-only skips them). Traps are read
//  from the YAML when the packed record has none (pack_viewer does not pack `traps`
//  yet; --strict turns that into a failure).
//
//      node tools/ci/check_missions.js build/agent_director/studio.html [--packed-only] [--strict]
//           [--only=<level id>] [--paths-dir=DIR]
// ===========================================================================
"use strict";

const fs = require("fs");
const vm = require("vm");
const path = require("path");
const cp = require("child_process");

const argv = process.argv.slice(2);
const flags = new Set(argv.filter((a) => a.startsWith("--")));
const file = argv.find((a) => !a.startsWith("--")) || "viewer/grided_studio.html";
const ROOT = path.resolve(__dirname, "..", "..");
const PACKED_ONLY = flags.has("--packed-only"), STRICT = flags.has("--strict");
const ONLY = (argv.find((a) => a.startsWith("--only=")) || "").slice(7);     // --only=<level id>: one level
const PATHS_DIR = (argv.find((a) => a.startsWith("--paths-dir=")) || "").slice(12);  // where build_mN.py --paths wrote
const html = fs.readFileSync(file, "utf8");

let failures = 0, warnings = 0;
const fail = (msg) => { console.error(`FAIL ${msg}`); failures++; };
const pass = (msg) => console.log(`  ok   ${msg}`);
const warn = (msg) => { console.log(`  WARN ${msg}`); warnings++; };
const check = (cond, okMsg, failMsg) => (cond ? pass(okMsg) : fail(failMsg || okMsg));
const r1 = (v) => (typeof v === "number" ? v.toFixed(1) : String(v));

// ---------------------------------------------------------------------------
//  campaign YAMLs (python: scripts/pack_viewer.py's own level_json)
// ---------------------------------------------------------------------------
function campaignYaml() {
  const py = `
import sys, os, json, re
root = sys.argv[1]
sys.path.insert(0, os.path.join(root, "scripts"))
import yaml
import pack_viewer as pv
mdir = os.path.join(root, "content", "missions")
import tempfile
tmpobj = tempfile.TemporaryDirectory(prefix="gf_missions_")      # removed again on exit
tmpdir = tmpobj.name
out = []
names = sorted(n for n in os.listdir(mdir) if re.match(r"^m[2-9]_.*\\.yaml$", n))
for name in names:
    rel = "content/missions/" + name
    with open(os.path.join(root, rel), "r", encoding="utf-8") as fh:
        text = fh.read()
    doc = yaml.safe_load(text) or {}
    st = doc.get("studio") or {}
    has = "\\nstudio:" in text
    lid = str(st.get("level_id") or name[:-5])
    rec, err = None, None
    if not has:
        try:
            # gridc's stair runs, expanded as the simulation does (simulation.hpp), into a temporary copy
            boxes = []
            for b in (doc.get("world") or {}).get("boxes") or []:
                if "stairs" in b:
                    s = b["stairs"]
                    for i in range(int(s.get("count", 1))):
                        boxes.append({"id": "%s#%d" % (b.get("id", "stairs"), i), "material": s.get("material", "concrete"),
                                      "flags": s.get("flags", ["solid"]),
                                      "min": [s["x0"] + i * s["step_m"], 0.0, s["z_min"]],
                                      "max": [s["x0"] + (i + 1) * s["step_m"], s["rise_m"] * (i + 1), s["z_max"]]})
                else:
                    boxes.append(b)
            doc["world"]["boxes"] = boxes
            tmp = os.path.join(tmpdir, "greybox_" + name)
            with open(tmp, "w", encoding="utf-8") as fh:
                yaml.safe_dump(doc, fh, sort_keys=False)
            rec = pv.level_json(root, lid, tmp)
        except Exception as e:
            err = "%s: %s" % (type(e).__name__, e)
    out.append({"file": rel, "n": int(name[1]), "mission": doc.get("mission", name[:-5]), "level_id": lid,
                "has_studio": has, "traps": doc.get("traps") or [], "district": doc.get("district", ""), "record": rec, "error": err})
print(json.dumps(out))
tmpobj.cleanup()
`;
  const res = cp.spawnSync("python3", ["-c", py, ROOT], { encoding: "utf8", maxBuffer: 256 * 1024 * 1024 });
  if (res.status !== 0) { fail(`could not read the campaign YAMLs: ${(res.stderr || "").trim().split("\n").pop()}`); return []; }
  const out = JSON.parse(res.stdout);
  for (const y of out) if (y.error) fail(`${y.file}: pack_viewer.level_json failed on the greybox YAML: ${y.error}`);
  return out;
}
const human = (s) => String(s || "").replace(/^m\d+_/, "").replace(/_/g, " ").toUpperCase();

// ---------------------------------------------------------------------------
//  the vm (a permissive WebGL2 stub, a recording 2D context; check_levels.js)
// ---------------------------------------------------------------------------
function boot(opts) {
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
  const logs = [];
  const capture = (kind) => (...a) => { logs.push(kind + " " + a.map((x) => (x && x.stack) || String(x)).join(" ")); };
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
    console: { log() {}, info() {}, debug() {}, warn: capture("warn"), error: capture("error") },
    Math, JSON, Set, Map, Number, String, Array, Object, Boolean, Symbol, Error, RegExp, Promise,
    Float32Array, Float64Array, Uint8Array, Uint16Array, Uint32Array, Int32Array, DataView, TextEncoder, TextDecoder,
    FileReader: function FileReader() {}, isFinite, parseFloat, parseInt,
    atob: (b) => Buffer.from(b, "base64").toString("binary"),
  };
  if (opts.hash) { sandbox.location = { hash: opts.hash, search: "" }; sandbox.window.location = sandbox.location; }
  sandbox.globalThis = sandbox;
  const context = vm.createContext(sandbox);
  const run = (src) => vm.runInContext(src, context);
  const scripts = [...html.matchAll(/<script>([\s\S]*?)<\/script>/g)].map((m) => m[1]);
  try {
    for (const src of scripts) {
      vm.runInContext(src, context, { filename: "studio.js", timeout: 60000 });
      if (src.indexOf("window.__GRIDFALL_LEVELS__ =") >= 0 && opts.inject) opts.inject(sandbox.window.__GRIDFALL_LEVELS__);
    }
  } catch (e) {
    console.error(`FAIL the studio threw while booting: ${e.message}\n${e.stack}`);
    process.exit(1);
  }
  const W = sandbox.window, st = W.__studio;
  const key = (k, extra) => { for (const fn of winListeners.keydown || []) fn(Object.assign({ key: k, code: k, repeat: false, preventDefault() {} }, extra || {})); };
  const keyup = (k) => { for (const fn of winListeners.keyup || []) fn({ key: k, code: k, repeat: false, preventDefault() {} }); };
  const hud = () => {
    hudText.length = 0;
    try { run("drawLiveHud()"); } catch (e) { logs.push("error drawLiveHud threw: " + e.message); }
    return hudText.slice();
  };
  return { sandbox, W, st, run, key, keyup, hud, logs, hudText };
}

// ---------------------------------------------------------------------------
//  the levels to check
// ---------------------------------------------------------------------------
const yamls = campaignYaml();
const packedProbe = (() => {
  const m = /window\.__GRIDFALL_LEVELS__ = ([\s\S]*?);<\/script>/.exec(html);
  try { return m ? JSON.parse(m[1].replace(/<\\\//g, "</")) : null; } catch (e) { return null; }
})();
const packedIds = new Set(packedProbe ? packedProbe.levels.map((l) => l.id) : []);
const packedMissions = new Map(packedProbe ? packedProbe.levels.map((l) => [l.mission, l.id]) : []);
const injected = [], trapPatched = [];
function inject(DATA) {
  if (!DATA) return;
  // traps: the packed record lacks them until pack_viewer packs `traps`
  for (const y of yamls) {
    const lid = packedMissions.get(y.mission);
    if (!lid) continue;
    const rec = DATA.levels.find((l) => l.id === lid);
    if (rec && rec.traps === undefined && !(rec.studio && rec.studio.traps) && y.traps.length) { rec.traps = y.traps; trapPatched.push(lid); }
  }
  if (PACKED_ONLY) return;
  // greybox campaign missions (no studio: section yet): pack_viewer's record + a minimal studio section
  const add = yamls.filter((y) => !y.has_studio && y.record && !packedMissions.has(y.mission) && !packedIds.has(y.level_id));
  for (const y of add) {
    const rec = y.record;
    rec.studio = Object.assign({ level_id: y.level_id, title: `LEVEL ${y.n + 1} - ${human(y.mission)}`, subtitle: human(y.district),
      briefing: "Greybox build of " + y.mission + ": the director drives its objective sheet until tools/levels/build_m" + y.n + ".py replaces it." }, rec.studio || {});
    rec.traps = y.traps;
    DATA.levels.push(rec);
    injected.push(rec.id);
  }
  // a packed level may already name its successor (studio.next_level) before that one is rebuilt:
  // the injected greybox takes that id, so the chain is exercised as it will be
  const order = yamls.map((y) => DATA.levels.find((l) => l.mission === y.mission)).filter(Boolean);
  for (let i = 1; i < order.length; i++) {
    const prev = order[i - 1], rec = order[i];
    const want = prev.studio && prev.studio.next_level;
    if (!injected.includes(rec.id) || !want || DATA.levels.some((l) => l.id === want)) continue;
    injected[injected.indexOf(rec.id)] = want;
    rec.id = want; rec.studio.level_id = want;
  }
  // campaign order for next_level on the injected ones
  const campaign = order.map((l) => l.id);
  for (const id of injected) {
    const rec = DATA.levels.find((l) => l.id === id);
    const i = campaign.indexOf(id);
    if (!rec.studio.next_level && i >= 0 && i + 1 < campaign.length) rec.studio.next_level = campaign[i + 1];
  }
}

console.log("mission director");
const H = boot({ inject });
const { st, run, key, keyup, hud, sandbox: SB } = H;
if (!st || !st.level) { console.error("FAIL no __studio.level: is gridfall_level.js packed?"); process.exit(1); }
if (!st.mission) { console.error("FAIL no __studio.mission: is viewer/shared/gridfall_mission.js packed? (scripts/pack_viewer.py inlines it when present)"); process.exit(1); }
const lv = st.level, md = st.mission, LV = lv.runtime, LIVE = st.live, DATA = H.W.__GRIDFALL_LEVELS__;
const P = () => LIVE.player;
const tick = (sec) => st.simulate(sec);
const dist2 = (a, b) => Math.hypot(a[0] - b[0], a[2] - b[2]);
const isTut = (r) => !!(r && r.studio && (r.studio.tutorial || r.studio.exam || r.studio.director === false));
const campaignLevels = DATA.levels.filter((l) => !isTut(l) && (l.objectives || []).length);
const logMark = () => H.logs.length;
const logsSince = (n) => H.logs.slice(n).filter((l) => /GFMission|GFLevel|drawLiveHud|TypeError|ReferenceError/.test(l));

if (trapPatched.length) {
  const msg = `traps for ${trapPatched.join(", ")} injected from the YAML: scripts/pack_viewer.py level_json does not pack "traps" yet`;
  if (STRICT) fail(msg); else warn(msg);
}
if (injected.length) pass(`greybox campaign YAMLs without a studio: section checked through pack_viewer.level_json: ${injected.join(", ")}`);
check(campaignLevels.length > 0, `${campaignLevels.length} campaign level(s) to direct: ${campaignLevels.map((l) => l.id).join(", ")}`,
  "no packed non-tutorial level with objectives (nothing for the director to run)");

// ===========================================================================
//  global: Rainline, Level 1, the level select
// ===========================================================================
console.log("rainline + level 1 untouched, level select");
{
  const n0 = logMark();
  check(lv.id() === "rainline" && md.state().active === false && md.state().phase === "inactive",
    "headless boot: Rainline, director inactive");
  let t = hud();
  check(!t.some((s) => s === "OBJECTIVES" || s === "M  LEVELS"), "Rainline HUD carries no director sheet");
  // M opens the select on Rainline
  const paused0 = LIVE.paused;
  key("m");
  let s = md.state();
  const want = ["recess_rush", "rainline"].concat(campaignLevels.map((l) => l.id));
  check(s.select.open && LIVE.paused && want.every((id) => s.select.items.includes(id)) && s.select.items[1] === "rainline",
    `M opens the level select on Rainline: ${s.select.items.join(", ")}`, `select ${JSON.stringify(s.select)}`);
  t = hud();
  check(t.includes("PROJECT SCORPION  ·  LEVEL SELECT") && t.some((x) => /^LEVEL 2 - RAINLINE/.test(x)), "the select draws over the HUD (Rainline listed as Level 2)");
  key("ArrowDown"); key("ArrowUp");
  check(md.state().select.index === s.select.index, "arrow keys move the selection");
  key("m");
  check(!md.state().select.open && LIVE.paused === paused0, "M closes it and restores the pause state");
  // pick Level 1 from the select
  key("m");
  const i1 = md.state().select.items.indexOf("recess_rush");
  while (md.state().select.index !== i1) key("ArrowDown");
  key("Enter");
  s = md.state();
  check(lv.id() === "recess_rush" && !s.select.open && !LIVE.paused, "ENTER on Level 1 loads it and unpauses");
  check(!s.active && st.tutorial.state().active, "Level 1: the director stays out, the tutorial director runs it");
  tick(1.0);
  t = hud();
  check(!t.some((x) => x === "OBJECTIVES" || x === "M  LEVELS" || x === "MISSION COMPLETE"), "Level 1 HUD carries no director sheet");
  check(!md.state().active && md.state().objectives.length === 0, "Level 1 after a second of play: still no director");
  key("m");
  check(md.state().select.open && LIVE.paused, "M opens the select over Level 1 too");
  key("Escape");
  check(!md.state().select.open && !LIVE.paused, "Escape closes it");
  for (const k of ["m", "w", "s", "enter", "arrowdown", "arrowup"]) keyup(k === "enter" ? "Enter" : k);
  // back to Rainline through the select
  key("m");
  const ir = md.state().select.items.indexOf("rainline");
  while (md.state().select.index !== ir) key("ArrowDown");
  key("Enter");
  check(lv.id() === "rainline" && !LIVE.paused && !md.state().active, "the select loads Rainline back");
  const bad = logsSince(n0);
  check(bad.length === 0, "no HUD / script errors on Rainline and Level 1", bad.slice(0, 3).join(" | "));
}

// ===========================================================================
//  per level helpers
// ===========================================================================
function ground(x, z, fromY) { return SB.groundHeight(x, z, 0.3, fromY); }
function tp(p, yaw) {
  let y = ground(p[0], p[2], (p[1] || 0) + 1.2);
  if (!(y > -7)) y = p[1] || 0;
  st.teleport(p[0], y, p[2]);
  if (yaw !== undefined) st.aim(yaw, -0.05);
}
const volume = (id) => LV.volumes.find((v) => v.id === id);
const agent = (n) => lv.agent(n);
function freeSpot(c, rMin, rMax, wantLos) {
  for (let r = rMin; r <= rMax; r += 1) {
    for (let k = 0; k < 16; k++) {
      const a = k * Math.PI / 8;
      const x = c[0] + Math.sin(a) * r, z = c[2] + Math.cos(a) * r;
      const y = ground(x, z, c[1] + 1.2);
      if (!(y > -7) || Math.abs(y - c[1]) > 0.6) continue;
      if (SB.boxOverlapAt(x, y + 0.05, z, 0.34, 1.75)) continue;
      if (wantLos && !SB.hasLOS([x, y + 1.5, z], [c[0], c[1] + 1.2, c[2]])) continue;
      return [x, y, z];
    }
  }
  return null;
}
function face(p) {
  const e = run("eyePos()");
  st.aim(Math.atan2(p[0] - e[0], p[2] - e[2]), Math.atan2(p[1] - e[1], Math.hypot(p[0] - e[0], p[2] - e[2])));
}
function unlock(...ids) { for (const id of ids) LV.kit.unlocked.add(id); }
function shootAt(a, side, maxShots) {
  let n = 0;
  for (; n < (maxShots || 80) && !a.dead; n++) {
    face([a.pos[0], a.pos[1] + 1.15, a.pos[2]]);
    st.fire(side);
    tick(2 / 60);
    const slot = side === "r" ? LIVE.weapons.right : LIVE.weapons.left;
    for (let i = 0; i < 400 && (slot.reload > 0 || slot.cooldown > 0); i++) tick(1 / 60);
  }
  return n;
}
function godOn() { run("DEV.god = true"); }
function godOff() { run("DEV.god = false"); }
function load(id) {
  const r = md.load(id);
  if (r !== id) return false;
  key("Enter");                               // skip the briefing
  godOn();
  return true;
}
// stop the guards from noticing (tests that need a quiet world)
function pacify(except) {
  for (const a of LIVE.agents) {
    if (a.dead || (except && except.includes(a))) continue;
    a.state = "patrol"; a.alert = 0; a.radio = 0;
  }
}
function sneakBehind(a, d) {
  const x = a.pos[0] - Math.sin(a.yaw) * (d || 1.0), z = a.pos[2] - Math.cos(a.yaw) * (d || 1.0);
  st.teleport(x, a.pos[1], z);
  st.aim(a.yaw, -0.05);
}
function inFrontOf(a, d) {
  const x = a.pos[0] + Math.sin(a.yaw) * (d || 1.2), z = a.pos[2] + Math.cos(a.yaw) * (d || 1.2);
  st.teleport(x, a.pos[1], z);
  st.aim(Math.atan2(a.pos[0] - x, a.pos[2] - z), -0.05);
}
// the blade in the right hand, its cooldown clear
function blade() { unlock("cqc-blade"); st.setWeapon("right", "cqc-blade"); LIVE.weapons.right.cooldown = 0; }
function respawnForget() {
  // a death sends everyone back to their rounds (gridfall_level.js liveRespawn)
  P().hp = 0; P().dead = true; P().respawn = 0.1;
  tick(0.3);
}
function agentBodies(list, a) {
  return list.filter((i) => i.hash >= 31 && i.hash <= 38 && Math.hypot(i.c[0] - a.pos[0], i.c[2] - a.pos[2]) < 0.6).length +
    list.filter((i) => i.hash >= 71 && i.hash <= 79 && Math.hypot(i.c[0] - a.pos[0], i.c[2] - a.pos[2]) < 0.6).length;
}
function instances() { return SB.buildLiveInstances(false, false) || []; }

// ===========================================================================
//  per level
// ===========================================================================
const pathsUsed = [];
for (const rec of campaignLevels.filter((l) => !ONLY || l.id === ONLY)) {
  const id = rec.id;
  console.log(`level ${id}${injected.includes(id) ? " (greybox YAML, injected)" : ""}`);
  const n0 = logMark();
  try {
    // ---- loader -----------------------------------------------------------
    check(lv.load(id) === id, `load('${id}')`);
    const recs = st.state.boxRecords;
    check(recs.length === rec.boxes.length && recs.every((b, i) => b.id === i), `${recs.length} boxes swapped in, ids dense`);
    check(!!lv.grid() && lv.grid().nx > 0, `spatial grid ${lv.grid() ? lv.grid().nx + "x" + lv.grid().nz : "missing"}`);
    check(dist2(P().pos, rec.spawn) < 0.01, `Kira at the spawn ${rec.spawn.join(", ")}`);
    check(LIVE.agents.length === rec.agents.length && LIVE.agents.every((a) => [0, 1, 2].every((k) => Number.isFinite(a.pos[k]))),
      `${LIVE.agents.length} agents placed`);
    // ---- director: briefing, sheet ----------------------------------------
    let s = md.state();
    check(s.active && s.level === id && s.phase === "briefing" && s.titleCard, "director active, briefing card up", JSON.stringify({ a: s.active, p: s.phase }));
    const ids = s.objectives.map((o) => o.id);
    check(JSON.stringify(ids) === JSON.stringify(rec.objectives.map((o) => String(o.id))), `objective sheet: ${ids.join(" > ")}`);
    check(s.objectives.every((o) => (o.requires.length ? o.state === "locked" : o.state === "active")),
      "objectives without requirements start active, the rest locked");
    let t = hud();
    const title = rec.studio.title || "";
    const first = s.objectives.find((o) => o.state === "active");
    check((!title || t.includes(title)) && t.includes("ENTER  SKIP") && (!first || t.includes("OBJECTIVE  ·  " + first.label)) && !t.includes("OBJECTIVES"),
      `HUD: briefing card "${title}" with the first objective (the sheet waits under it)`);
    const Lo = md.layout(1280, 720, 1);
    check(Lo.sheet.x >= 640 && Lo.sheet.x + Lo.sheet.w <= Lo.safe.x1 && Lo.sheet.y >= Lo.safe.y0 &&
      Lo.boss.y < Lo.safe.y1 && Lo.title.y > Lo.safe.y0 + 100,
      `layout inside the free viewport: sheet at ${Math.round(Lo.sheet.x)},${Math.round(Lo.sheet.y)} (top right, clear of the top-centre clock)`);
    key("Enter");
    t = hud();
    check(md.state().phase === "play" && t.includes("OBJECTIVES") && t.includes("M  LEVELS") && !t.includes("ENTER  SKIP"),
      "ENTER skips the briefing: the objective sheet and the level-select hint");
    godOn();
    tick(0.5);
    check(!LIVE.paused && !P().dead, "half a second of play: running, alive");

    // ---- the sheet, for real ----------------------------------------------
    const done = (oid) => md.state().objectives.find((o) => o.id === oid).state === "done";
    const firstCp = (rec.studio.checkpoints || []).length === 0;
    let deathTested = false, guard = 0, toastSeen = false;
    for (;;) {
      s = md.state();
      if (s.complete || guard++ > 40) break;
      const act = s.objectives.filter((o) => o.state === "active");
      if (!act.length) break;
      for (const o of act) {
        let ok = false, note = "";
        const before = md.state().objectives.find((x) => x.id === o.id);
        if (before.state !== "active") continue;
        if (o.type === "reach_volume" || o.type === "interact_volume") {
          const v = volume(o.volume);
          if (!v) { fail(`${o.id}: volume ${o.volume} is not in the level`); continue; }
          if (o.maxHeat !== null) {
            LIVE.heat = o.maxHeat + 1.3;
            tp(v.c);
            pacify();
            tick(0.25);
            const b = md.state().objectives.find((x) => x.id === o.id);
            const ht = hud();
            check(b.state === "active" && b.heatBlocked && ht.some((x) => x.indexOf("HEAT TOO HIGH") === 0),
              `${o.id}: inside ${o.volume} at heat ${Math.floor(LIVE.heat)} > ${o.maxHeat} it stays open ("HEAT TOO HIGH - LOSE THEM")`);
            LIVE.heat = Math.min(LIVE.heat, o.maxHeat + 0.5);
          }
          tp(v.c);
          pacify();
          if (o.type === "reach_volume") { tick(0.25); note = `reached ${o.volume}`; }
          else {
            tick(0.1);
            const pr = md.state().prompt;
            st.mount();                          // E (the studio's toggleMount, wrapped)
            LIVE.input.keys.e = true;
            tick(0.5);
            const mid = md.state().interact;
            const ht = hud();
            tick(0.8);
            LIVE.input.keys.e = false;
            note = `held E in ${o.volume} (prompt ${pr || "-"}, progress ${r1(mid)} s at 0.5 s, HUD "${ht.find((x) => x.indexOf("HOLD E") === 0) || "-"}")`;
          }
          ok = done(o.id);
        } else if (o.type === "destroy_structure") {
          const mem = recs.filter((b) => b.graph === o.target);
          const list = mem.length ? mem : recs.filter((b) => b.name === o.target);
          // weakest members first: the supports, like a player with a 12 ga
          list.sort((a, b) => (a.hp || 0) - (b.hp || 0));
          for (const b of list) { if (done(o.id)) break; SB.destroyBox(b); tick(0.1); }
          const down = list.filter((b) => LIVE.destroyed.has(b.id)).length;
          ok = done(o.id); note = `${down}/${list.length} members of ${o.target} down (need ${o.need})`;
        } else if (o.type === "collect_intel") {
          for (const p of LV.pickups.filter((q) => q.kind === "intel" && !q.taken)) {
            if (done(o.id)) break;
            tp(p.pos); tick(0.15);
          }
          ok = done(o.id); note = `walked over ${LV.pickups.filter((q) => q.kind === "intel" && q.taken).length} Winters Files`;
        } else if (o.type === "survive_ticks") {
          tick(o.need / 60 * 0.5);
          const half = md.state().objectives.find((x) => x.id === o.id);
          check(half.state === "active" && half.progress > o.need * 0.4 && half.progress < o.need,
            `${o.id}: half way the timer reads ${Math.round(half.progress)}/${o.need} ticks`);
          tick(o.need / 60 * 0.5 + 0.3);
          ok = done(o.id); note = `held out ${o.need} ticks`;
        } else if (o.type === "eliminate_target" || o.type === "execute_target") {
          const a = agent(o.target);
          if (!a) { fail(`${o.id}: no agent named ${o.target}`); continue; }
          const m = a.md || {};
          if (o.type === "execute_target" || m.boss === "winters") {
            // the blade from behind on an unaware target (the shadow flank)
            if (!(a.state === "patrol" && a.alert < 0.6)) respawnForget();
            pacify();
            sneakBehind(a, 1.0);
            tick(1 / 60);
            const pr = md.state().prompt;
            lv.interact();
            tick(0.1);
            ok = done(o.id); note = `crept up behind ${o.target} and used the blade (prompt "${pr}"): killed by ${a.mdKilledBy}`;
          } else {
            const spot = freeSpot(a.pos, 4, 9, true);
            if (spot) tp(spot);
            if (m.boss === "raptor" && m.plated) {
              unlock("40mm-gl"); st.setWeapon("right", "40mm-gl");
              for (let k = 0; k < 6 && a.md.plated; k++) { shootAt(a, "r", 1); tick(1.0); }
              note = `40 mm sheared the plates (${a.md.plated ? "still plated" : "stripped"}), `;
            }
            unlock("smg-9"); st.setWeapon("left", "smg-9");
            const shots = shootAt(a, "l", 160);
            if (!a.dead) {
              for (let k = 0; k < 40 && !a.dead; k++) SB.damageAgent(a, 60, [0, 0, 1], st.weapons["smg-9"]);
              note += `${shots} shots missed too often, finished by direct hits; `;
            }
            tick(0.1);
            ok = done(o.id); note += `${o.target} down after ${shots} rounds (killed by ${a.mdKilledBy})`;
          }
        } else {
          tick(0.1);
          ok = done(o.id); note = `type ${o.type} (no browser rule: never blocks)`;
          if (!ok) { md.complete(o.id); ok = done(o.id); note += ", completed through the API"; }
        }
        check(ok, `${o.id} (${o.type}): ${note}`, `${o.id} (${o.type}) not done: ${note}`);
        if (!ok) md.complete(o.id);
        if (ok && !toastSeen) {
          toastSeen = true;
          const tt = hud();
          check(tt.some((x) => x.indexOf("OBJECTIVE COMPLETE  -  ") === 0), "completion toast drawn (by the director, under the sheet)");
        }
        // a death right after the first objective: back at the checkpoint, the sheet intact
        if (!deathTested && md.state().objectives.some((x) => x.state === "active")) {
          deathTested = true;
          const doneBefore = md.state().objectives.filter((x) => x.state === "done").map((x) => x.id);
          const cpBefore = LV.checkpoint ? LV.checkpoint.id : null;
          godOff();
          P().hp = 1;
          run("(function(){ const P = LIVE.player; P.hp = 0; P.dead = true; P.respawn = 4.0; })()");
          tick(0.1);
          const dr = md.state().deathReason;
          const ht = hud();
          tick(4.3);
          godOn();
          const after = md.state().objectives.filter((x) => x.state === "done").map((x) => x.id);
          check(!P().dead && dr && ht.includes(dr) && ht.some((x) => x.indexOf("BACK TO ") === 0) &&
            doneBefore.every((x) => after.includes(x)),
            `death mid-mission: "${dr}" under KIRA DOWN, respawned at ${LV.checkpoint ? LV.checkpoint.id : "?"}, ${after.length} objective(s) kept` +
            (firstCp ? ` (auto-checkpoint ${cpBefore})` : ""));
        }
      }
    }
    s = md.state();
    check(s.complete, `whole sheet done: ${s.objectives.map((o) => o.id + (o.forced ? "*" : "")).join(", ")}`);
    // ---- the end -----------------------------------------------------------
    for (let i = 0; i < 20 && !md.state().card; i++) tick(0.5);
    s = md.state();
    const C = s.card;
    check(!!C && LIVE.paused && s.phase === "card", `mission complete card${C && C.arrested ? " (after the sheriff's arrest)" : ""}`);
    if (C) {
      check(["time", "kills", "alarms", "heat", "peakHeat", "files", "filesMax", "grade", "score"].every((k) => C[k] !== undefined) &&
        /^[SABCD]$/.test(C.grade),
        `card: time ${r1(C.time)} s (par ${C.par}), kills ${C.kills}, alarms ${C.alarms}, peak heat ${C.peakHeat}, files ${C.files}/${C.filesMax}, deaths ${C.deaths}, grade ${C.grade} (${C.score})`);
      t = hud();
      check(t.includes("MISSION COMPLETE") || t.includes("MISSION COMPLETE  ·  THE ENDING"), "card drawn");
      check(t.some((x) => x.indexOf(C.next ? "ENTER  NEXT: " : "ENTER  LEVEL SELECT") === 0), `card footer: ${C.next ? "ENTER NEXT: " + C.nextTitle : "ENTER LEVEL SELECT"}, T RETRY`);
      const lc = LIVE.time;
      tick(1);
      check(LIVE.time === lc, "the card holds the world still");
      // ENTER chains on
      key("Enter");
      if (C.next) {
        const nx = DATA.levels.find((l) => l.id === C.next);
        const nxCampaign = nx && !isTut(nx) && (nx.objectives || []).length;
        check(lv.id() === C.next && !LIVE.paused && (nxCampaign ? md.state().active && md.state().phase === "briefing" : !md.state().active),
          `ENTER continues to ${C.next}${nxCampaign ? " (its briefing up)" : ""}`);
      } else {
        check(md.state().select.open, "last level: ENTER opens the level select (CAMPAIGN COMPLETE)");
        key("Escape");
      }
    }
    // ---- retry (T) ---------------------------------------------------------
    load(id);
    md.completeAll();
    for (let i = 0; i < 20 && !md.state().card; i++) tick(0.5);
    key("t");
    s = md.state();
    check(lv.id() === id && s.phase === "briefing" && !LIVE.paused && s.objectives.every((o) => (o.requires.length ? o.state === "locked" : o.state === "active")),
      "T on the card retries the level: briefing up, sheet reset");

    // ---- traps -------------------------------------------------------------
    const traps = rec.traps || rec.studio.traps || [];
    if (!traps.length) pass("no traps in this mission");
    traps.forEach((T, ti) => {
      load(id);
      pacify();
      if (T.kind === "lockdown_door") {
        const b = lv.box(T.box);
        check(!!b && LIVE.destroyed.has(b.id) && !SB.boxOverlapAt(b.c[0], b.min[1] + 0.05, b.c[2], 0.05, 0.1),
          `trap ${ti} lockdown_door: ${T.box} stands open until the trap fires`);
      }
      const before = LIVE.agents.length;
      const how = triggerTrap(T);
      let s1 = md.state().traps[ti];
      if (!(s1.state >= 1)) { fail(`trap ${ti} ${T.kind} on ${T.trigger}: did not trigger (${how})`); return; }
      const fuse = +T.fuse_ticks || 0;
      // the rigged charge: Kira and a guard inside the radius, with a line to the core
      let kiraHp = null, guardA = null, guardHp = 0, inRange = [];
      if (T.kind === "explosive") {
        const c = [T.pos[0], T.pos[1] || 0, T.pos[2]];
        inRange = recs.filter((b) => (b.flags & 2) && !LIVE.destroyed.has(b.id) && Math.hypot(b.c[0] - c[0], b.c[2] - c[2]) <= (+T.radius_m || 4));
        const spot = freeSpot(c, 1, 3, true);
        if (spot) { tp(spot); godOff(); P().hp = 100; kiraHp = 100; }
        const gs = freeSpot(c, 1, 3, true);
        guardA = LIVE.agents.find((a) => !a.dead && a.md && !a.md.boss) ||
          (gs ? md.spawn({ pos: gs, team: "grid", role: "guard", hp: 100, state: "patrol" }) : null);
        if (guardA && gs) { guardA.pos[0] = gs[0]; guardA.pos[1] = gs[1]; guardA.pos[2] = gs[2]; guardHp = guardA.hp; } else guardA = null;
      }
      if (T.kind === "lockdown_door") {
        if (fuse > 0) {
          const ht = hud();
          check(ht.some((x) => x.indexOf("⚠ LOCKDOWN") === 0), "lockdown countdown on the sheet");
        }
      }
      if (T.kind === "explosive" && fuse > 0) {
        const ht = hud();
        check(ht.some((x) => x.indexOf("⚠ RIGGED CHARGE") === 0) && instances().some((i) => i.hash === 80), "rigged charge: countdown on the sheet, the charge drawn");
      }
      const ex0 = LIVE.explosions.length;
      let sawBlast = false;
      for (let k = 0; k < fuse + 30 && md.state().traps[ti].state !== 2; k++) { tick(1 / 60); if (LIVE.explosions.length > ex0) sawBlast = true; }
      if (LIVE.explosions.length > ex0) sawBlast = true;
      s1 = md.state().traps[ti];
      check(s1.state === 2, `trap ${ti} ${T.kind} on ${T.trigger} (${how}) fired after its ${fuse}-tick fuse`);
      const spawned = LIVE.agents.slice(before);
      if (T.kind === "elite_guards" || T.kind === "delta_strike") {
        const v = volume(T.portal);
        const team = T.kind === "delta_strike" ? "delta" : "grid";
        const near = spawned.filter((a) => a.mdSpawned && v && dist2(a.pos, v.c) < 4 && a.md && a.md.team === team);
        const n = Math.max(1, T.count | 0);
        if (T.kind === "elite_guards") {
          check(near.length === n && near.every((a) => a.atu && a.hp === 160 && a.role === "atu_elite" && a.state === "engage"),
            `${n} Grid elites (160 HP, hunting) at ${T.portal}`,
            `${n} Grid elites at ${T.portal}: ${JSON.stringify(spawned.map((a) => [a.name, a.role, a.hp, a.state, a.md && a.md.team, v ? +dist2(a.pos, v.c).toFixed(1) : null]))}`);
        } else {
          const lead = near.find((a) => a.name === "reaper");
          check(near.length === n && !!lead && lead.hp === 320 && near.filter((a) => a !== lead).every((a) => a.hp === 140),
            `Delta Squad at ${T.portal}: REAPER (320 HP) + ${n - 1} operators (140 HP), team delta`);
          const ins = instances();
          check(lead && agentBodies(ins, lead) >= 5 && ins.some((i) => i.hash === 79), "Delta drawn in their own colours (visor strobe)");
        }
      } else if (T.kind === "lockdown_door") {
        const b = lv.box(T.box);
        check(!LIVE.destroyed.has(b.id) && SB.boxOverlapAt(b.c[0], b.min[1] + 0.05, b.c[2], 0.05, 0.1), `${T.box} sealed: solid again`);
      } else if (T.kind === "explosive") {
        const gone = inRange.filter((b) => LIVE.destroyed.has(b.id)).length;
        check(sawBlast && gone === inRange.length, `rigged blast at ${T.pos.join(",")}: explosion, ${gone}/${inRange.length} destructible boxes in ${T.radius_m} m gone`);
        if (kiraHp !== null) check(P().hp < kiraHp || P().dead, `Kira inside the radius takes the blast (${r1(P().hp)} HP left)`);
        if (guardA) check(guardA.dead || guardA.hp < guardHp, `a guard inside the radius takes it too (${r1(guardA.hp)} HP${guardA.dead ? ", dead" : ""}, not on Kira's sheet)`);
        godOn();
      } else if (T.kind === "sheriff_cordon") {
        const n = Math.max(1, T.count | 0 || 4), r = +T.radius_m || 3;
        const ring = spawned.filter((a) => a.md && a.md.team === "delta" && a.md.frozen);
        check(ring.length === n && ring.every((a) => dist2(a.pos, P().pos) < r + 0.6), `sheriff's cordon: ${ring.length} Delta operators in a ${r} m ring, holding fire`);
        const p0 = P().pos.slice();
        LIVE.input.keys.w = true;
        tick(2.5);
        LIVE.input.keys.w = false;
        check(md.state().arrest && dist2(P().pos, p0) < 0.05, "the arrest holds Kira still");
        const ht = hud();
        check(ht.some((x) => x.indexOf("KIRA RAYNE HUNTER, YOU ARE UNDER ARREST") === 0), "arrest captions in letterbox");
        for (let i = 0; i < 20 && !md.state().card; i++) tick(0.5);
        const C2 = md.state().card;
        check(!!C2 && C2.arrested && /EXTRADITION/.test(C2.epilogue), "the ending card: arrested, extradition ordered");
      }
    });

    // ---- bosses ------------------------------------------------------------
    for (const ag of rec.agents.filter((a) => ["phantom", "raptor", "winters"].includes(a.role))) bossChecks(id, ag);

    // ---- factions: Delta and Grid in sight of each other ----------------------
    {
      load(id);
      let g = LIVE.agents.find((a) => !a.dead && a.md && a.md.team === "grid" && !a.md.boss);
      if (!g) {
        // only bosses on the roster: a Grid elite stands in
        const at = freeSpot(rec.spawn, 4, 12, true);
        if (at) { g = md.spawn({ pos: at, team: "grid", role: "atu_elite", atu: true, hp: 160 }); pass(`only bosses on the roster: a Grid elite stands in at ${at.map((v) => v.toFixed(1)).join(",")}`); }
      }
      if (!g) warn("no Grid agent to put in a crossfire");
      else {
        const spot = freeSpot(g.pos, 6, 12, true);
        if (!spot) warn(`no open spot within 12 m of ${g.name} with a line of sight: crossfire skipped`);
        else {
          // Kira out of it (god mode, out of their sight) so the fight is theirs
          const far = [rec.spawn, ...LV.volumes.map((v) => v.c)].sort((p, q) => dist2(q, g.pos) - dist2(p, g.pos))[0];
          tp(far);
          const d1 = md.spawn({ pos: spot, team: "delta", role: "rifleman", hp: 140 });
          const d2 = md.spawn({ pos: [spot[0] + 0.7, spot[1], spot[2] + 0.4], team: "delta", role: "rifleman", hp: 140 });
          g.state = "engage"; g.alert = 1;
          const hp0 = { g: g.hp, d: d1.hp + d2.hp };
          const seen = new Set();
          for (let k = 0; k < 60 * 6; k++) { tick(1 / 60); for (const x of LIVE.tracers) if (x.faction) seen.add(x); }
          const tr = seen.size;
          const S2 = md.state().stats;
          check(S2.factionShots.grid > 0 && S2.factionShots.delta > 0 && tr > 0,
            `three-way: Delta fired ${S2.factionShots.delta}, Grid fired back ${S2.factionShots.grid} (${tr} tracers drawn), ${S2.factionHits} hits`);
          check(g.hp < hp0.g || g.dead || d1.hp + d2.hp < hp0.d, `the rounds land: ${g.name} ${r1(g.hp)} HP${g.dead ? " (dead)" : ""}, Delta ${r1(d1.hp + d2.hp)}/${hp0.d}`);
        }
      }
    }
    // ---- bot playthrough (optional) ------------------------------------------
    const mN = (/^m(\d)_/.exec(rec.mission || "") || [])[1];
    // build/mN_paths.json (tools/ci convention), build/<level_id>_paths.json, a builder's own build/agent_mN/
    const cands = [];
    if (PATHS_DIR) cands.push(path.resolve(PATHS_DIR, `m${mN}_paths.json`), path.resolve(PATHS_DIR, `${id}_paths.json`));
    if (mN) cands.push(path.join(ROOT, `build/m${mN}_paths.json`));
    cands.push(path.join(ROOT, `build/${id}_paths.json`));
    if (mN) cands.push(path.join(ROOT, `build/agent_m${mN}/m${mN}_paths.json`));
    const pf = cands.find((p) => fs.existsSync(p));
    if (pf) { pathsUsed.push(`${id} <- ${path.relative(ROOT, pf)}`); botPlay(id, pf); }
    else pass(`no bot paths for ${id} (build/${mN ? "m" + mN : id}_paths.json): bot playthrough skipped`);
  } catch (e) {
    fail(`${id}: the check threw: ${e.message}\n${e.stack}`);
  }
  const bad = logsSince(n0);
  check(bad.length === 0, `${id}: no HUD / script errors`, `${id}: ${bad.slice(0, 3).join(" | ")}`);
}

// how a trap's trigger is pulled, the way the mission would
function triggerTrap(T) {
  switch (T.trigger) {
    case "alarm": {
      const g = LIVE.agents.find((a) => !a.dead && a.md && a.md.team === "grid" && !a.md.boss);
      if (!g) { run("LIVE.alarm = true"); return "alarm set (no guard)"; }
      g.state = "radio"; g.radio = st.rules.radioSeconds || 1.5; g.alert = 1;
      tick((st.rules.radioSeconds || 1.5) + 0.2);
      return `${g.name} called it in (alarm ${LIVE.alarm})`;
    }
    case "intel": {
      const p = LV.pickups.find((q) => q.kind === "intel" && !q.taken);
      if (!p) return "no intel";
      tp(p.pos); tick(0.1);
      return `file ${p.file} taken`;
    }
    case "volume": { const v = volume(T.volume); if (v) { tp(v.c); tick(0.1); } return `walked into ${T.volume}`; }
    case "boss_alert": {
      const b = T.agent ? agent(T.agent) : LIVE.agents.find((a) => a.md && a.md.boss);
      if (!b) return "no boss";
      SB.damageAgent(b, 5, [0, 0, 1], st.weapons["9mm-suppressed"]);
      tick(1 / 60);
      return `${b.name} hit by a round`;
    }
    case "boss_dead": {
      const b = T.agent ? agent(T.agent) : LIVE.agents.find((a) => a.md && a.md.boss);
      if (!b) return "no boss";
      if (b.md && b.md.boss === "winters") { pacify(); sneakBehind(b, 1.0); tick(1 / 60); lv.interact(); }
      else { if (b.md && b.md.plated) SB.damageAgent(b, 100, [0, 0, 0], null); for (let k = 0; k < 60 && !b.dead; k++) SB.damageAgent(b, 80, [0, 0, 1], st.weapons["smg-9"]); }
      tick(1 / 60);
      return `${b.name} killed (${b.mdKilledBy})`;
    }
    default: return "unknown trigger " + T.trigger;
  }
}

function bossChecks(id, ag) {
  const name = ag.id, role = ag.role;
  const a0 = () => agent(name);
  if (role === "phantom") {
    load(id); pacify();
    let a = a0();
    const far = freeSpot(a.pos, 8, 14, true) || freeSpot(a.pos, 5, 8, true);
    if (far) tp(far);
    tick(0.2); pacify(); tick(0.1);
    check(a.md.camo && agentBodies(instances(), a) === 0, "PHANTOM at rest: camouflaged, nothing drawn");
    let ph = null;
    try { ph = st.photo.characters(); } catch (e) { ph = null; }
    if (Array.isArray(ph)) check(!ph.some((c) => c.pos === a.pos), "PHANTOM left out of the photoreal character list while camouflaged");
    let ht = hud();
    check(!ht.includes("PHANTOM"), "no boss bar while he is unseen");
    const hp0 = a.hp;
    SB.damageAgent(a, 10, [0, 0, 1], st.weapons["9mm-suppressed"]);
    check(!a.md.camo && a.md.reveal >= 170 && a.hp === hp0 - 10 && agentBodies(instances(), a) >= 5,
      `a round reveals him for ~3 s (reveal ${Math.round(a.md.reveal)} ticks), full damage (${hp0} -> ${a.hp})`);
    ht = hud();
    check(ht.includes("PHANTOM") && ht.includes("REVEALED"), "boss bar: PHANTOM, REVEALED");
    // the ambush: he hunts her down and strikes from the shimmer
    godOff(); P().hp = 100;
    const S0 = md.state().stats.ambushes;
    let k = 0;
    for (; k < 60 * 12 && md.state().stats.ambushes === S0; k++) tick(1 / 60);
    check(md.state().stats.ambushes > S0 && P().hp <= 70 + 1e-6, `PHANTOM hunts her and ambushes with the blade (30 HP; ${r1(P().hp)} left after ${r1(k / 60)} s)`);
    // death by ambush: the reason line
    P().hp = 20;
    for (k = 0; k < 60 * 6 && !P().dead; k++) tick(1 / 60);
    const dr = md.state().deathReason;
    ht = hud();
    check(P().dead && /PHANTOM/.test(dr || "") && ht.includes(dr), `killed by him: "${dr}"`);
    tick(4.5); godOn();
    check(!P().dead, "respawned at the checkpoint");
    // Venom resolves the shimmer inside 6 m
    load(id); pacify();
    a = a0();
    const near = freeSpot(a.pos, 3, 5, false);
    if (near) tp(near);
    tick(0.05); pacify();
    LIVE.venom.charge = 1;
    const camoBefore = a.md.camo;
    st.venom(); tick(0.05);
    check(camoBefore && !a.md.camo, "Scorpion Venom inside 6 m reveals him");
    st.venom(); LIVE.venom.held = false; tick(0.05);
    // CQC: thrown off without Venom, executed with it
    load(id); pacify();
    a = a0();
    blade(); inFrontOf(a, 1.2);
    godOff(); P().hp = 100;
    st.fire("r");
    check(P().hp === 80 && !a.dead && md.state().stats.counters === 1, "the blade without Venom: PHANTOM counters (20 HP)");
    LIVE.weapons.right.cooldown = 0; LIVE.venom.charge = 1; st.venom();
    inFrontOf(a, 1.2);
    st.fire("r");
    check(a.dead && a.mdKilledBy === "blade", "on Venom the blade executes him");
    st.venom(); godOn();
  } else if (role === "raptor") {
    load(id); pacify();
    let a = a0();
    check(a.md.plated && a.hp === a.maxHp, `RAPTOR: ${a.maxHp} HP behind plates`);
    let hp0 = a.hp;
    SB.damageAgent(a, 20, [0, 0, 1], st.weapons["9mm-suppressed"]);
    check(Math.abs(hp0 - a.hp - 2) < 1e-6 && a.md.plated, `rounds spall off the plates: 20 -> ${r1(hp0 - a.hp)} HP`);
    inFrontOf(a, 6);                       // the bar shows within 60 m; big levels spawn Kira further out
    const ht = hud();
    check(ht.includes("RAPTOR") && ht.some((x) => x.indexOf("PLATED") === 0), "boss bar: RAPTOR, PLATED");
    blade(); inFrontOf(a, 1.2); godOff(); P().hp = 100;
    st.fire("r");
    check(P().hp === 80 && a.md.plated, "the blade without Venom: thrown off the plating (20 HP)");
    godOn();
    hp0 = a.hp;
    SB.explode([a.pos[0] + 1, a.pos[1] + 0.5, a.pos[2]], { radius: 3, dmg: 60, wall: 0 });
    check(!a.md.plated && Math.abs(hp0 - a.hp - 120) < 1e-6, `a blast shears the plates (strip 120: ${r1(hp0)} -> ${r1(a.hp)})`);
    hp0 = a.hp;
    SB.damageAgent(a, 20, [0, 0, 1], st.weapons["9mm-suppressed"]);
    check(Math.abs(hp0 - a.hp - 20) < 1e-6, "stripped: rounds bite in full");
    // the Venom-dosed finisher on a plated RAPTOR: strips +150, he survives
    load(id); pacify();
    a = a0();
    blade(); LIVE.venom.charge = 1; st.venom();
    inFrontOf(a, 1.2);
    hp0 = a.hp;
    st.fire("r");
    check(!a.md.plated && !a.dead && Math.abs(hp0 - a.hp - 150) < 1e-6, `Venom blade finisher: plates shorn, -150 HP, still standing (${r1(a.hp)})`);
    st.venom();
    // a falling member strips the plates (the runtime's crush would kill outright)
    const fallen = st.state.boxRecords.find((b) => b.supports && b.supports.length);
    if (!fallen) pass("no supported member in this level: collapse strip not exercised here");
    else {
      load(id); pacify();
      a = a0();
      const b = st.state.boxRecords.find((x) => x.name === fallen.name);
      const y = ground(b.c[0], b.c[2], b.min[1] - 0.1);
      a.pos[0] = b.c[0]; a.pos[2] = b.c[2]; a.pos[1] = y > -7 ? y : a.pos[1];
      tick(1 / 60); pacify();
      hp0 = a.hp;
      for (const sid of b.supports) SB.destroyBox(st.state.boxRecords[sid]);
      tick(0.05);
      check(LIVE.destroyed.has(b.id) && !a.dead && !a.md.plated && Math.abs(hp0 - a.hp - 120) < 1e-6,
        `${b.name} comes down on him: plates sheared (-120), not crushed (${r1(a.hp)} HP)`);
    }
  } else if (role === "winters") {
    load(id); pacify();
    let a = a0();
    for (let k = 0; k < 30; k++) SB.damageAgent(a, 200, [0, 0, 1], st.weapons["smg-9"]);
    SB.explode([a.pos[0] + 1, a.pos[1] + 0.5, a.pos[2]], { radius: 3, dmg: 400, wall: 0 });
    check(!a.dead && a.hp >= 1, `gunfire and blasts never finish WINTERS (${r1(a.hp)} HP left)`);
    inFrontOf(a, 6);                       // the bar shows within 60 m; big levels spawn Kira further out
    const ht = hud();
    check(ht.includes("GENERAL BENTLEY WINTERS"), "boss bar: GENERAL BENTLEY WINTERS");
    load(id); pacify();
    a = a0();
    blade(); inFrontOf(a, 1.2);
    st.fire("r");
    check(!a.dead && a.md.alerted && a.state === "engage" && md.state().stats.counters === 1, "the blade from the front: he turns it, his guards close in");
    load(id); pacify();
    a = a0();
    sneakBehind(a, 1.0); tick(1 / 60);
    const pr = md.state().prompt;
    lv.interact();
    check(a.dead && a.takedown && a.mdKilledBy === "blade", `from behind, unaware: the shadow flank kills him (prompt "${pr}")`);
  }
}

// ---------------------------------------------------------------------------
//  bot playthrough (paths from tools/levels/build_mN.py --paths)
// ---------------------------------------------------------------------------
function botPlay(id, pf) {
  const plan = JSON.parse(fs.readFileSync(pf, "utf8"));
  load(id);
  LIVE.headlamp = false;
  const setKeys = (k) => { for (const n of ["w", "a", "s", "d", "c", "shift", " "]) LIVE.input.keys[n] = !!(k && k[n]); };
  let simT = 0, stuckAt = null;
  const step = (n) => { st.simulate(n / 60); simT += n / 60; };
  function goTo(wp, prev, isLast) {
    const tol = isLast ? 0.3 : 0.15;
    if (wp.air) {
      // a running jump needs a run-up now that the player has momentum (sprint 6.3 m/s at
      // 7 m/s^2 takes about 2.8 m): back off along the jump line, sprint through the
      // take-off point and jump there (as check_levels.js does)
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
        if (!jumped && !prev) { LIVE.input.keys[" "] = true; jumped = true; jumpAt = i; }
        step(1);
        if (jumpAt >= 0 && i === jumpAt + 2) LIVE.input.keys[" "] = false;
        if (!P().grounded) air = true;
        if (air && P().grounded) break;
        if (!air && jumped && i > jumpAt + 40) break;   // walked off a step without leaving the ground
      }
      setKeys({});
    }
    let best = Infinity, since = 0;
    for (let i = 0; i < 60 * 25; i++) {
      if (md.state().card || md.state().complete) { setKeys({}); return true; }
      const d = Math.hypot(wp.p[0] - P().pos[0], wp.p[2] - P().pos[2]);
      if (d < tol && Math.abs(wp.p[1] - P().pos[1]) < 0.6) { setKeys({}); return true; }
      if (d < best - 0.05) { best = d; since = 0; } else if (++since > 60 * 4) break;
      st.aim(Math.atan2(wp.p[0] - P().pos[0], wp.p[2] - P().pos[2]), -0.05);
      // the player has momentum (accel / brake in LIVE_RULES): let go of W once the stopping
      // distance reaches the waypoint, or she slides past it - off a stair landing, for one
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
  const walk = (pts) => { for (let i = 1; i < (pts || []).length; i++) if (!goTo(pts[i], pts[i - 1], i === pts.length - 1)) return false; return true; };
  function shoot(a) {
    if (a.weapon) { unlock(a.weapon); st.setWeapon(a.side === "l" ? "left" : "right", a.weapon); step(1); }
    for (const name of a.boxes || []) {
      const b = lv.box(name);
      if (!b) return false;
      for (let shot = 0; shot < 40 && !LIVE.destroyed.has(b.id); shot++) {
        face(b.c); st.fire(a.side || "r"); step(10);
        const slot = a.side === "l" ? LIVE.weapons.left : LIVE.weapons.right;
        while (slot.reload > 0 || slot.cooldown > 0) step(5);
      }
      if (a.until && LIVE.destroyed.has(lv.box(a.until).id)) break;
    }
    const target = a.until || (a.boxes || [])[(a.boxes || []).length - 1];
    return !target || LIVE.destroyed.has(lv.box(target).id);
  }
  const unknown = new Set();
  function doAction(a) {
    if (!a) return [true, ""];
    const g = a.agent ? agent(a.agent) : null;
    switch (a.kind) {
      case "shoot": { const ok = shoot(a); return [ok, ok ? `shot through ${a.until || (a.boxes || []).join("+")}` : "could not destroy"]; }
      case "takedown": case "blade": case "execute": {
        if (!g) return [false, `no agent ${a.agent}`];
        if (g.dead) return [true, `${a.agent} already down`];
        if (!(g.state === "patrol" && g.alert < 0.6)) return [true, `${a.agent} alerted, takedown skipped`];
        const bx = g.pos[0] - Math.sin(g.yaw) * 1.0, bz = g.pos[2] - Math.cos(g.yaw) * 1.0;
        goTo({ p: [bx, g.pos[1], bz], crouch: true, air: null }, null, true);
        st.aim(g.yaw, -0.05); step(1);
        lv.interact(); step(1);
        return [g.dead, g.dead ? `bladed ${a.agent} from behind` : "takedown failed"];
      }
      case "kill": {
        if (!g) return [false, `no agent ${a.agent}`];
        if (g.md && g.md.plated) { unlock("40mm-gl"); st.setWeapon("right", "40mm-gl"); for (let k = 0; k < 6 && g.md.plated; k++) { shootAt(g, "r", 1); step(60); } }
        unlock(a.weapon || "smg-9"); st.setWeapon("left", a.weapon || "smg-9");
        shootAt(g, "l", 200);
        return [g.dead, g.dead ? `shot ${a.agent}` : `${a.agent} survived`];
      }
      case "finisher": {
        if (!g) return [false, `no agent ${a.agent}`];
        blade(); LIVE.venom.charge = 1; if (!LIVE.venom.active) st.venom();
        face([g.pos[0], g.pos[1] + 1, g.pos[2]]); st.fire("r"); step(1);
        if (LIVE.venom.active) st.venom();
        return [true, "Venom blade finisher"];
      }
      case "interact": {
        if (a.pickup) { lv.interact(); step(1); const p = lv.state().pickups.find((x) => x.id === a.pickup); return [!!(p && p.taken), `picked up ${a.pickup}`]; }
        lv.interact(); LIVE.input.keys.e = true; step(Math.max(80, a.ticks || 0)); LIVE.input.keys.e = false;
        return [true, `held E${a.volume ? " in " + a.volume : ""}`];
      }
      case "hold": case "wait": case "survive": {
        const n = a.ticks || Math.round((a.seconds || 1) * 60);
        for (let i = 0; i < n && !md.state().card; i += 30) step(30);
        return [true, `held ${n} ticks`];
      }
      case "kit": return [lv.state().kit.includes(a.has), `kit has ${a.has}`];
      case "gate": { const gt = (LV.active.studio.gates || []).find((x) => x.box === a.box); for (let i = 0; i < 600 && gt && gt.open < 1; i++) step(1); return [!gt || gt.open >= 1, "gate open"]; }
      case "venom_shutter": { LIVE.venom.charge = 1; st.venom(); LIVE.venom.held = true; step(60); return [true, "Venom"]; }
      default: unknown.add(a.kind); return [true, `action '${a.kind}' unknown to this bot: skipped`];
    }
  }
  let okAll = true;
  for (const s of plan.stages || []) {
    let ok = true, note = "";
    if ((s.approach || []).length && !walk(s.approach)) { ok = false; note = "approach"; }
    if (ok && s.action) { const [o, n] = doAction(s.action); ok = o; note = n; }
    if (ok && !walk(s.path)) { ok = false; note = "path"; }
    if (ok && s.after) { const [o, n] = doAction(s.after); ok = o; note += (note ? "; " : "") + n; }
    if (ok) pass(`bot ${id}: ${s.name}${note ? " - " + note : ""} (t=${simT.toFixed(0)} s)`);
    else { fail(`bot ${id} stuck at '${s.name}' (${note}) ${JSON.stringify(stuckAt)}`); okAll = false; break; }
  }
  if (unknown.size) warn(`bot ${id}: unknown action kinds ${Array.from(unknown).join(", ")}`);
  if (okAll) {
    for (let i = 0; i < 30 && !md.state().card; i++) step(30);
    const s = md.state();
    check(s.complete, `bot ${id}: the sheet is done (${s.objectives.filter((o) => o.state === "done").length}/${s.objectives.length})`,
      `bot ${id}: walked the paths but the sheet is not done: ${s.objectives.filter((o) => o.state !== "done").map((o) => o.id).join(", ")}`);
  }
}

// ===========================================================================
//  #level=<id> boots straight into a campaign level
// ===========================================================================
if (campaignLevels.length) {
  console.log("boot with #level=");
  const first = campaignLevels[0].id;
  const H2 = boot({ inject, hash: "#level=" + first });
  const s2 = H2.W.__studio;
  const ms = s2.mission.state();
  check(s2.level.id() === first && ms.active && ms.phase === "briefing" && ms.level === first,
    `#level=${first}: boots into it with the director running (${ms.phase})`);
  s2.simulate(0.5);
  H2.key("Enter");
  const t2 = H2.hud();
  check(t2.includes("OBJECTIVES"), "its HUD shows the objective sheet");
  const bad = H2.logs.filter((l) => /GFMission|GFLevel|drawLiveHud|TypeError|ReferenceError/.test(l));
  check(bad.length === 0, "no errors on the #level boot", bad.slice(0, 3).join(" | "));
}

console.log(`bot paths: ${pathsUsed.length ? pathsUsed.join("; ") : "none found (build/mN_paths.json)"}`);
if (failures) { console.error(`FAIL missions: ${failures} check(s) failed${warnings ? `, ${warnings} warning(s)` : ""}`); process.exit(1); }
const nChecked = campaignLevels.filter((l) => !ONLY || l.id === ONLY).length;
console.log(`PASS missions: ${nChecked} campaign level(s) directed end to end (sheet, traps, bosses, factions, card, chaining)` +
  `${pathsUsed.length ? `, bot playthroughs: ${pathsUsed.map((p) => p.split(" ")[0]).join(", ")}` : ""}${warnings ? `; ${warnings} warning(s)` : ""}`);
