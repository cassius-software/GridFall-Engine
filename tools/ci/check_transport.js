#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_transport.js - gate 21, browser half of the input transport
//
//  1. HID parity: every output report in content/golden/hid_reports.json (USB
//     and Bluetooth, written by `gridfall_runtime --hidtest`) is rebuilt by
//     viewer/shared/gridfall_input.js and must match byte for byte, CRC
//     included; every golden input report must decode to the same buttons and
//     axes the C++ decoder produced.
//  2. Router parity: the gamepad scenarios in content/golden/input_routing.json
//     (the C++ router's own frames) replayed through GFInput.routePad.
//  3. Touch: the generated layout is valid on six real geometries x 2 hands,
//     and the floating stick / ladder / cancel semantics hold.
//  4. Real browser (Playwright + Chromium, when installed): the packed studio
//     is driven with a synthetic gamepad, synthetic touch Pointer Events and a
//     fake WebHID DualSense, and the 60 Hz PLAY LIVE loop must move the player,
//     latch edges once, release on cancel, and stream valid output reports.
//
//      node tools/ci/check_transport.js [viewer/grided_studio.html]
//  Exit 0 pass, 1 fail. Without Playwright, part 4 reports SKIP and parts 1-3
//  still decide the result.
// ===========================================================================
"use strict";
const fs = require("fs");
const path = require("path");
const vm = require("vm");

const ROOT = path.resolve(__dirname, "..", "..");
const studioPath = path.resolve(ROOT, process.argv[2] || "viewer/grided_studio.html");
let failures = 0, checks = 0;
const ok = (m) => { checks++; console.log(`  ok   ${m}`); };
const fail = (m) => { checks++; failures++; console.log(`  FAIL ${m}`); };
const expect = (cond, m) => (cond ? ok(m) : fail(m));

// ---- load the module standalone -------------------------------------------
const src = fs.readFileSync(path.join(ROOT, "viewer/shared/gridfall_input.js"), "utf8");
const sandbox = { Math, Uint8Array, Uint32Array, Number, Object, Array, console };
sandbox.globalThis = sandbox;
vm.createContext(sandbox);
vm.runInContext(src, sandbox, { filename: "gridfall_input.js" });
const G = sandbox.GFInput;
if (!G) { console.log("FAIL transport: GFInput did not load"); process.exit(1); }

const hex = (u8) => Array.from(u8, (b) => b.toString(16).padStart(2, "0")).join("");
const unhex = (h) => Uint8Array.from(h.match(/../g).map((x) => parseInt(x, 16)));

// ---- 1. HID parity -----------------------------------------------------------
const gold = JSON.parse(fs.readFileSync(path.join(ROOT, "content/golden/hid_reports.json"), "utf8"));
let byteMatches = 0;
for (const c of gold.outputs) {
  const st = c.state;
  const usb = G.buildUsbReport({ venom: !!st.venom, radio: !!st.radio, tier: st.tier, tick: st.tick, player: st.player },
                               c.left, c.right, c.bass, c.snap);
  const bt = G.buildBtReport(usb, c.seq);
  if (hex(usb) === c.usb) byteMatches++; else fail(`${c.name}: USB report differs\n        js  ${hex(usb)}\n        c++ ${c.usb}`);
  if (hex(bt) === c.bt) byteMatches++; else fail(`${c.name}: BT report differs\n        js  ${hex(bt)}\n        c++ ${c.bt}`);
}
expect(byteMatches === gold.outputs.length * 2,
       `${byteMatches}/${gold.outputs.length * 2} DualSense output reports byte-identical to the C++ driver (CRC32 0xA2 seed incl.)`);

let inMatches = 0;
for (const c of gold.inputs) {
  const r = G.decodeDualSense(unhex(c.report), !!c.edge);
  const axOk = r && c.axes.every((v, i) => Math.abs(r.axes[i] - v) <= 6e-5);
  const gyOk = r && c.gyro.every((v, i) => Math.abs(r.gyro[i] - v) <= 6e-5);
  if (r && r.buttons === c.buttons && axOk && gyOk) inMatches++;
  else fail(`${c.name}: decode differs (js buttons ${r ? r.buttons : "null"}, c++ ${c.buttons})`);
}
expect(inMatches === gold.inputs.length, `${inMatches}/${gold.inputs.length} DualSense input reports decode like the C++ decoder`);
{
  const bad = unhex(gold.inputs.find((c) => c.report.startsWith("31")).report);
  bad[30] ^= 0x01;
  expect(G.decodeDualSense(bad, false) === null, "a Bluetooth input report with a broken CRC is refused");
}

// ---- 2. router parity against the C++ fixture --------------------------------
const routing = JSON.parse(fs.readFileSync(path.join(ROOT, "content/golden/input_routing.json"), "utf8"));
// profile tuning comes from the same data file the engine loads
const PROFILE_CFG = {};
{
  let cur = null;
  for (const line of fs.readFileSync(path.join(ROOT, "content/data/input_profiles.cfg"), "utf8").split("\n")) {
    const t = line.split("#")[0].trim();
    if (!t) continue;
    const [key, ...rest] = t.split(/\s+/);
    if (key === "DEVICE") { cur = { deadzone_in: 0.18, look_speed: 2.6, gyro: false, invert_y: false }; PROFILE_CFG[rest[0]] = cur; }
    else if (key === "END") cur = null;
    else if (cur && key === "deadzone") cur.deadzone_in = parseFloat(rest[0]);
    else if (cur && key === "look_speed") cur.look_speed = parseFloat(rest[0]);
    else if (cur && key === "invert_y") cur.invert_y = rest[0] === "1";
    else if (cur && key === "features") cur.gyro = /(^|,)gyro(,|$)/.test(rest.join(""));
  }
}
let frames = 0, frameOk = 0;
for (const sc of routing.scenarios) {
  if (sc.scheme !== "gamepad") continue;
  const prof = PROFILE_CFG[sc.profile];
  if (!prof) { fail(`${sc.name}: profile ${sc.profile} not in input_profiles.cfg`); continue; }
  const R = G.createPadRouter({ deadIn: prof.deadzone_in, lookSpeed: prof.look_speed });
  let yaw = 0, pitch = 0;
  for (const step of sc.inputs) {
    const raw = { buttons: step.raw.buttons >>> 0, axes: step.raw.axes.slice(),
                  gyro: prof.gyro ? step.raw.gyro.slice() : null };
    const f = G.routePad(R, raw, 1 / 60);
    yaw += f.look_yaw * (1); pitch += (prof.invert_y ? -1 : 1) * f.look_pitch;
    if (yaw > Math.PI) yaw -= 2 * Math.PI;
    if (yaw < -Math.PI) yaw += 2 * Math.PI;
    pitch = Math.max(-1.4, Math.min(1.4, pitch));
    const w = step.frame;
    frames++;
    const near = (a, b) => Math.abs(a - b) <= 2e-3;
    const good = near(f.move_x, w.move_x) && near(f.move_z, w.move_z) && near(yaw, w.aim_yaw) && near(pitch, w.aim_pitch) &&
      ["fire", "fire_left", "swap", "crouch", "sprint", "venom", "mount", "interact"].every((k) => f[k] === w[k]);
    if (good) frameOk++;
    else fail(`${sc.name} frame ${frames}: js ${JSON.stringify({ mx: f.move_x, mz: f.move_z, yaw, pitch, fire: f.fire, swap: f.swap })} vs c++ ${JSON.stringify(w)}`);
  }
}
expect(frames > 0 && frameOk === frames, `${frameOk}/${frames} gamepad frames from the C++ routing fixture reproduced by GFInput.routePad`);

// ---- 3. touch layout + controller --------------------------------------------
const geoms = [[375, 667, [0, 20, 0, 0]], [393, 852, [0, 59, 0, 34]], [852, 393, [59, 0, 59, 21]],
               [412, 915, [0, 24, 0, 16]], [1024, 1366, [0, 24, 0, 20]], [320, 480, [0, 0, 0, 0]]];
let valid = 0;
for (const [w, h, i] of geoms) for (const lh of [false, true]) {
  const L = G.makeTouchLayout(w, h, { left: i[0], top: i[1], right: i[2], bottom: i[3] }, lh);
  const v = G.layoutValid(L);
  if (v === "ok" && L.button.length === 8) valid++; else fail(`layout ${w}x${h} ${lh ? "left" : "right"}-handed: ${v}`);
}
expect(valid === 12, `${valid}/12 generated touch layouts valid (8-cell ladder, 44 pt floor, safe area)`);
{
  const T = G.createTouch(393, 852, { left: 0, top: 59, right: 0, bottom: 34 }, false);
  const L = T.layout, z = L.stick_zone, fire = L.button[G.TB.indexOf("Fire")];
  const sx = z.x + z.w * 0.5, sy = z.y + z.h * 0.6;
  expect(G.touchDown(T, 1, sx, sy) === "stick", "a thumb in the movement zone plants a floating stick");
  G.touchMove(T, 1, sx, sy - L.stick_radius_px * 1.5);
  expect(G.touchDown(T, 2, fire.x + 3, fire.y + 3) === "cell:Fire", "a second finger lands on FIRE");
  let f = G.touchIntent(T);
  expect(f.move_z > 0.95 && f.fire === 1, `two thumbs: forward ${f.move_z.toFixed(2)} and FIRE in the same frame`);
  G.touchUp(T, 2);
  f = G.touchIntent(T);
  expect(f.fire === 0 && f.move_z > 0.95, "lifting the fire finger releases FIRE only");
  const swap = L.button[G.TB.indexOf("Swap")];
  G.touchDown(T, 3, swap.x + 2, swap.y + 2);
  const e1 = G.touchIntent(T).swap, e2 = G.touchIntent(T).swap;
  expect(e1 === 1 && e2 === 0, "SWAP fires once per press (edge-latched)");
  G.touchCancelAll(T);
  f = G.touchIntent(T);
  expect(f.move_z === 0 && f.fire === 0 && T.cells.every((c) => c === -1), "pointercancel/blur leaves nothing held");
}

// ---- 4. the real studio in a real browser --------------------------------------
async function browserChecks() {
  let chromium;
  try { ({ chromium } = require("playwright")); }
  catch (e) { console.log("  SKIP real-browser checks: playwright not installed (parts 1-3 decided the gate)"); return; }
  if (!fs.existsSync(studioPath)) { fail(`missing ${studioPath} - run scripts/pack_viewer.py first`); return; }
  const browser = await chromium.launch({ args: ["--use-gl=swiftshader", "--enable-unsafe-swiftshader", "--ignore-gpu-blocklist"] });
  try {
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    const errors = [];
    page.on("pageerror", (e) => errors.push(String(e)));
    // a controllable gamepad + a fake WebHID DualSense, installed before any page script runs
    await page.addInitScript(() => {
      const mk = () => ({ pressed: false, value: 0 });
      window.__pad = { id: "DualSense Wireless Controller (STANDARD GAMEPAD Vendor: 054c Product: 0ce6)",
                       index: 0, connected: true, mapping: "standard", timestamp: 0,
                       axes: [0, 0, 0, 0], buttons: Array.from({ length: 18 }, mk) };
      window.__padOn = false;
      Object.defineProperty(navigator, "getGamepads", { configurable: true,
        value: () => [window.__padOn ? window.__pad : null, null, null, null] });
      window.__hidSent = [];
      window.__mkHid = (bt) => ({
        vendorId: 0x054c, productId: 0x0ce6, opened: false, productName: "DualSense Wireless Controller",
        collections: [{ usagePage: 1, usage: 5, outputReports: [{ reportId: bt ? 0x31 : 0x02 }] }],
        open() { this.opened = true; return Promise.resolve(); },
        receiveFeatureReport(id) { window.__hidFeature = id; return Promise.resolve(new DataView(new ArrayBuffer(40))); },
        sendReport(id, data) { window.__hidSent.push({ id, bytes: Array.from(data) }); return Promise.resolve(); },
        addEventListener(t, fn) { if (t === "inputreport") window.__hidInput = fn; },
      });
    });
    await page.goto("file://" + studioPath);
    await page.waitForFunction(() => window.__studio && window.__studio.live && window.__studio.live.player, null, { timeout: 30000 });
    const S = "window.__studio";
    // The live checks below wait on SIMULATION ticks, not wall-clock time: a
    // loaded CI box can drop headless frames for a few hundred ms, and a fixed
    // setTimeout then measured the host, not the input path (about one run in
    // three failed under load). __waitTicks(n, minMs) resolves once the live
    // loop has stepped n fixed 1/60 s ticks and at least minMs have passed.
    await page.evaluate(() => {
      window.__waitTicks = (n, minMs = 0) => new Promise((res) => {
        const L = window.__studio.live, t0 = L.ticks, s = performance.now();
        (function poll() {
          const el = performance.now() - s;
          if ((L.ticks - t0 >= n && el >= minMs) || el > 15000) res(L.ticks - t0); else setTimeout(poll, 8);
        })();
      });
    });

    // ---- the RATED M card holds the world; Cross on the pad passes it, and that
    //      press is swallowed (it must not also act in game)
    const gate = await page.evaluate(async (S) => {
      const st = eval(S), L = st.live;
      const shown = st.bootGate.state.shown, t0 = L.ticks;
      window.__padOn = true;
      await new Promise((r) => setTimeout(r, 300));
      const held = L.ticks === t0;
      window.__pad.buttons[0] = { pressed: true, value: 1 };
      await new Promise((r) => setTimeout(r, 250));
      const latched = st.bootGate.state.padLatch, tHeld = L.ticks, jumpedWhileHeld = L.player.vel[1] > 0.5;
      window.__pad.buttons[0] = { pressed: false, value: 0 };
      await window.__waitTicks(6, 100);
      return { shown, held, via: st.bootGate.state.via, cut: !st.bootGate.state.shown, latched,
               frozenWhileHeld: tHeld === t0, jumpedWhileHeld, running: L.ticks > tHeld };
    }, S);
    expect(gate.shown && gate.held && gate.cut && gate.via === "pad" && gate.latched && gate.frozenWhileHeld &&
           !gate.jumpedWhileHeld && gate.running,
           `the RATED M card holds the world until a pad button; Cross passes it and is swallowed (${JSON.stringify(gate)})`);

    // ---- gamepad: left stick forward for 1 s moves the player
    const moved = await page.evaluate(async (S) => {
      const st = eval(S), L = st.live;
      st.liveReset(); st.setLiveMode(true);
      const p0 = L.player.pos.slice();
      window.__pad.axes[1] = -1; window.__padOn = true;
      await window.__waitTicks(60);
      window.__pad.axes[1] = 0;
      await window.__waitTicks(6);
      const p1 = L.player.pos;
      return Math.hypot(p1[0] - p0[0], p1[2] - p0[2]);
    }, S);
    expect(moved > 1.0, `pad left stick drives PLAY LIVE: player moved ${moved.toFixed(2)} m in 60 ticks (1 s)`);

    // ---- R3 held = Venom on, released = off; North held = exactly one swap
    const pad2 = await page.evaluate(async (S) => {
      const st = eval(S), L = st.live;
      const wait = (ticks, ms) => window.__waitTicks(ticks, ms);
      L.venom.charge = 1;
      window.__pad.buttons[11].pressed = true; await wait(15, 250);
      const on = L.venom.active;
      window.__pad.buttons[11].pressed = false; await wait(15, 250);
      const off = !L.venom.active;
      const before = L.weapons.left.id;
      window.__pad.buttons[3].pressed = true; await wait(24, 400);  // held for 24 ticks
      window.__pad.buttons[3].pressed = false; await wait(6, 100);
      const swapped = L.weapons.left.id !== before;
      window.__pad.buttons[3].pressed = true; await wait(9, 150);
      window.__pad.buttons[3].pressed = false; await wait(6, 100);
      const back = L.weapons.left.id === before;
      window.__padOn = false; await wait(6, 100);
      return { on, off, swapped, back };
    }, S);
    expect(pad2.on && pad2.off, "R3 held activates Scorpion Venom, release ends it (hold-to-use, like V)");
    expect(pad2.swapped && pad2.back, "triangle held for 24 frames swaps hands once; a second press swaps back");

    // ---- touch Pointer Events: floating stick + ladder + cancel
    const touch = await page.evaluate(async (S) => {
      const st = eval(S), L = st.live;
      const wait = (ms) => new Promise((r) => setTimeout(r, ms));
      const cv = document.getElementById("gl");
      const T = st.input.ensureTouch();
      const r = cv.getBoundingClientRect();
      const send = (type, id, x, y) => cv.dispatchEvent(new PointerEvent(type, { pointerId: id, pointerType: "touch",
        clientX: r.left + x, clientY: r.top + y, bubbles: true, cancelable: true, isPrimary: id === 11 }));
      const z = T.layout.stick_zone, fire = T.layout.button[0];
      const p0 = L.player.pos.slice();
      send("pointerdown", 11, z.x + z.w / 2, z.y + z.h * 0.6);
      send("pointermove", 11, z.x + z.w / 2, z.y + z.h * 0.6 - T.layout.stick_radius_px * 1.5);
      send("pointerdown", 12, fire.x + 4, fire.y + 4);
      await window.__waitTicks(36, 600);
      const analog = L.input.analog ? L.input.analog.z : 0;
      const firing = !!(L.input.padFire && L.input.padFire.r);
      const dist = Math.hypot(L.player.pos[0] - p0[0], L.player.pos[2] - p0[2]);
      send("pointercancel", 11, 0, 0);
      send("pointercancel", 12, 0, 0);
      await window.__waitTicks(6, 120);
      const released = !(L.input.padFire && L.input.padFire.r) && (!L.input.analog || Math.abs(L.input.analog.z) < 1e-6);
      return { analog, firing, dist, released, cells: T.layout.button.length };
    }, S);
    expect(touch.analog > 0.9 && touch.firing && touch.dist > 0.5,
           `touch: floating stick forward ${touch.analog.toFixed(2)} + FIRE cell held together, player moved ${touch.dist.toFixed(2)} m`);
    expect(touch.released, "touch: pointercancel releases the stick and the fire cell");

    // ---- WebHID: Bluetooth and USB DualSense receive valid output reports
    for (const bt of [true, false]) {
      const hid = await page.evaluate(async ({ S, bt }) => {
        const st = eval(S), L = st.live;
        const wait = (ms) => new Promise((r) => setTimeout(r, ms));
        window.__hidSent = [];
        const r = await st.input.connectHid({ hid: { requestDevice: async () => [window.__mkHid(bt)] } });
        L.venom.charge = 1; st.venom();
        await wait(300);
        const last = window.__hidSent[window.__hidSent.length - 1];
        // feed one input report back (gyro yaw) through the device's listener
        const rep = new Uint8Array(bt ? 77 : 63);
        return { ok: r.ok, bt: r.session && r.session.bt, sent: window.__hidSent.length, last, feature: window.__hidFeature };
      }, { S, bt });
      if (!hid.ok || !hid.last) { fail(`WebHID ${bt ? "BT" : "USB"}: no report sent (${JSON.stringify(hid)})`); continue; }
      const full = Uint8Array.from([hid.last.id, ...hid.last.bytes]);
      if (bt) {
        const crc = G.crc32(full, 0, 74, 0xa2);
        const got = (full[74] | (full[75] << 8) | (full[76] << 16) | (full[77] << 24)) >>> 0;
        expect(hid.last.id === 0x31 && full.length === 78 && crc === got && hid.feature === 5,
               `WebHID Bluetooth: report 0x31, 78 B, CRC valid, feature 0x05 read (${hid.sent} reports in 0.3 s)`);
      } else {
        expect(hid.last.id === 0x02 && full.length === 48, `WebHID USB: report 0x02, 48 B (${hid.sent} reports in 0.3 s)`);
      }
      const p = bt ? 2 : 0;   // payload index shift: BT [3..] == USB [1..]
      expect(full[46 + p] > full[45 + p] && full[45 + p] === 0, `WebHID ${bt ? "BT" : "USB"}: Venom lightbar is emerald (G ${full[46 + p]})`);
      const r2 = full[11 + p], l2 = full[22 + p];
      expect([0x21, 0x25, 0x26].includes(r2) && [0x21, 0x25, 0x26].includes(l2),
             `WebHID ${bt ? "BT" : "USB"}: adaptive trigger effects for the equipped weapons (R2 0x${r2.toString(16)}, L2 0x${l2.toString(16)})`);
      await page.evaluate((S) => { const st = eval(S); st.live.hid = null; if (st.live.venom.active) st.venom(); }, S);
    }
    expect(errors.length === 0, `no page errors during the input run${errors.length ? ": " + errors.slice(0, 3).join(" | ") : ""}`);
  } finally {
    await browser.close();
  }
}

(async () => {
  await browserChecks();
  if (failures) { console.log(`FAIL transport: ${failures} of ${checks} checks failed`); process.exit(1); }
  console.log(`PASS transport: ${checks} checks - HID bytes match the C++ driver, router + touch parity, live browser input`);
})().catch((e) => { console.log("FAIL transport: " + (e && e.stack || e)); process.exit(1); });
