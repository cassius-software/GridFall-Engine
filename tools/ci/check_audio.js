#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_audio.js - gate 25 (WebAudio half): acoustics parity with
//  the C++ golden, the procedural DSP graph, and what it actually renders.
//
//  1. parity    viewer/shared/gridfall_audio.js (GFAcoustics) re-evaluates every
//               case in content/golden/acoustics.json (written by
//               `gridfall_runtime --audiotest`) over the same boxes: tables
//               identical, paths / wall counts / portals exact, gains, cutoffs,
//               RT60 and LFE within 1e-5 relative (C++ floats vs JS doubles).
//  2. drill     the beat generator's note lists: silent at heat 0, layers added
//               tier by tier, every 808 inside 40-60 Hz and in F minor, slides,
//               the half-time snare, deterministic.
//  3. render    in Chromium, the packed studio's GFAudio renders through an
//               OfflineAudioContext and the samples are measured: the 5.1 graph
//               (LFE on channel 3), the gunshot's crack + 40-60 Hz sub drop,
//               occlusion low-pass, gain, reverb tail length, snap, brass,
//               radio band, rotor blade rate, heartbeat, the -24 dB / 120 ms
//               hitstop duck before the slam, and the drill beat itself.
//  4. live      a real AudioContext in the page: the sound button starts it,
//               live fire plays voices, the drill tier follows heat.
//  2b. model    (node) K-weighting derived from BS.1770's 48 kHz coefficients
//               (they come back exactly; 44.1 kHz has the same response), the
//               Mach-cone crack time vs a brute-force earliest-shock search,
//               ISO 9613-1 air absorption, weapon profiles for every kind /
//               studio weapon, the mixer model (DAW solo, OFF, presets, MANUAL
//               over AUTO, solo never stored, sanitised storage that never
//               throws), the histogram loudness meter vs brute-force gating,
//               and the loudness rider (feed-forward: the master fader is never
//               undone, no overshoot, fast way down).
//  5. mixer     rendered: the bus graph; each source heard with its bus soloed
//               and digital silence when that bus is muted / another is soloed
//               / its fader is OFF (sends and LFE included); music OFF; 30
//               rifle shots with every fader at +6 dB: what the limiters alone
//               let through (clipper bypassed) within 0.5 dB of the -1 dBFS
//               ceiling on every channel, the LFE included, and nothing over
//               the ceiling with the clipper; per-channel meters (a hard-panned
//               sound reads its own level in stereo, 5.1 and 7.1); the
//               supersonic crack ahead of the blast downrange and absent for a
//               suppressed subsonic round; right of camera heard on the right
//               (HRTF, equal-power, 5.1) at two yaws; the 7.1.4 height layer
//               and the 5.1 fold; distance delay; the air-absorption chain's
//               response band by band against ISO 9613-1 at 30 / 120 / 400 m;
//               slapback off a wall; brass by floor material; automix ducking
//               (MANUAL left alone; an inaudible shot or a casing ducks
//               nothing) and its cost per shot; the loudness meter (-20 dBFS
//               sine = -20 LUFS); the rider on a real engine. Repeatability:
//               the same seed builds a bit-identical graph (every node,
//               connection, parameter event and buffer); the rendered samples
//               of two runs agree only to about -80 dB of peak, not bit for
//               bit (the browser sums 3+ connections into one input in an
//               order it does not keep), and the gate checks that bound.
//  6. options   the mixer panel in the page (keyboard, touch, AUTO / MANUAL,
//               no keys leaking into the game, a key held when it opens is
//               still released), the solo / mute warning on the button, a
//               reload restoring the settings from localStorage, and a second
//               page whose storage throws.
//  4b. live     the listener follows the player's yaw with no new sound; a
//               guard's shot near her tank or in the same tick as her SMG
//               stays a guard's carbine; the 12 ga's spent hull lands as a hull.
//
//      node tools/ci/check_audio.js viewer/grided_studio.html
//  Exit: 0 pass, 1 fail, 2 skip (playwright/chromium absent - parity and
//  drill checks still run and must pass).
// ===========================================================================
"use strict";

const fs = require("fs");
const path = require("path");

const file = process.argv[2] && !process.argv[2].startsWith("--") ? process.argv[2] : "viewer/grided_studio.html";
let failures = 0;
const ok = (m) => console.log("  ok   " + m);
const X_db = (v) => Math.round(20 * Math.log10(Math.max(1e-12, v)));
const fail = (m) => { failures++; console.log("  FAIL " + m); };

// ---------------------------------------------------------------------------
// 1. parity with the C++ golden
// ---------------------------------------------------------------------------
require(path.resolve("viewer/shared/gridfall_audio.js"));
const A = globalThis.GFAcoustics, G = globalThis.GFAudio;
const golden = JSON.parse(fs.readFileSync("content/golden/acoustics.json", "utf8"));
{
  let tablesOk = golden.materials.length === A.MATERIALS.length && golden.sounds.length === A.SOUNDS.length;
  golden.materials.forEach((m, i) => m.forEach((v, j) => { if (Math.abs(v - A.MATERIALS[i][j]) > 1e-6) tablesOk = false; }));
  golden.sounds.forEach((s, i) => s.forEach((v, j) => { if (Math.abs(v - A.SOUNDS[i][j]) > 1e-6) tablesOk = false; }));
  if (!tablesOk) fail("JS material / sound tables differ from src/audio/acoustics.hpp");
  else ok(`tables: ${A.MATERIALS.length} materials, ${A.SOUNDS.length} sound kinds identical to the C++ header`);

  const w = A.makeWorld(golden.boxes);
  let n = 0, worst = 0, mism = 0;
  const paths = [0, 0, 0];
  for (const ph of golden.phases) {
    for (const b of w.boxes) b.active = true;
    for (const id of ph.inactive) A.setActive(w, id, false);
    for (const id of ph.portals) A.addPortal(w, id);
    for (const c of ph.cases) {
      const r = A.evaluate(w, [c[0], c[1], c[2]], [c[3], c[4], c[5]], c[6]);
      for (const [a, b] of [[r.gain, c[7]], [r.lowpass, c[8]], [r.rt60, c[9]], [r.lfe, c[10]], [r.lfeHz, c[11]], [r.distance, c[12]]]) {
        const abs = Math.abs(a - b);
        if (abs > 1e-7) worst = Math.max(worst, abs / Math.max(1e-6, Math.abs(b)));
      }
      if (r.path !== c[13] || r.walls !== c[14] || r.portal !== c[15]) mism++;
      paths[c[13]]++;
      n++;
    }
  }
  if (mism) fail(`${mism}/${n} golden cases disagree on path / walls / portal`);
  else if (worst > 1e-5) fail(`JS acoustics drift from C++ by ${worst.toExponential(2)} relative`);
  else if (!paths[0] || !paths[1] || !paths[2]) fail(`golden does not exercise every path kind (${paths})`);
  else ok(`parity: ${n} C++ cases re-evaluated in JS (clear ${paths[0]}, through walls ${paths[1]}, via portal ${paths[2]}), worst ${worst.toExponential(2)} relative`);

  // hitstop curve + cue delays
  const hold = A.duckGainAt(7199), rel = A.duckGainAt(7200 + 1800), back = A.duckGainAt(7200 + 3600);
  const exe = A.cue(w, A.SOUND.Execution, [0, 1.5, 0], [1, 1.5, 0]);
  if (Math.abs(20 * Math.log10(hold) + 24) > 1e-3 || Math.abs(rel - (1 + A.K.duckGain) / 2) > 1e-6 || back !== 1)
    fail(`hitstop curve wrong: ${hold} / ${rel} / ${back}`);
  else if (!exe.ducks || Math.abs(exe.delay - 0.12) > 1e-12) fail(`execution cue does not slam after 120 ms (delay ${exe.delay})`);
  else ok("hitstop: -24.000 dB held 7,200 subticks (120 ms), 60 ms release; executions and collapses slam at +120 ms");
}

// ---------------------------------------------------------------------------
// 2. the drill beat as data
// ---------------------------------------------------------------------------
{
  const D = G.DRILL;
  const pcs = new Set(D.scalePcs);
  let bad = [];
  if (G.drillPattern(0, 0).length !== 0) bad.push("tier 0 is not silent");
  const counts = [];
  for (let tier = 1; tier <= 6; tier++) {
    let n = 0;
    for (let bar = 0; bar < 4; bar++) {
      const ev = G.drillPattern(tier, bar);
      n += ev.length;
      if (JSON.stringify(ev) !== JSON.stringify(G.drillPattern(tier, bar))) bad.push(`tier ${tier} bar ${bar} not deterministic`);
      for (const e of ev) {
        if (e.type === "808") {
          for (const m of [e.note, e.slideTo].filter((x) => x !== undefined)) {
            const hz = G.midiHz(m);
            if (hz < 40 || hz > 60) bad.push(`808 note ${m} is ${hz.toFixed(1)} Hz`);
            if (!pcs.has(((m % 12) + 12) % 12)) bad.push(`808 note ${m} outside F minor`);
          }
        }
        if (e.type === "stab" || e.type === "pad") for (const m of e.notes) if (!pcs.has(m % 12)) bad.push(`${e.type} note ${m} outside F minor`);
        if (e.type === "bell" && !pcs.has(e.note % 12)) bad.push(`bell ${e.note} outside F minor`);
      }
      if (tier >= 2 && !ev.some((e) => e.type === "808")) bad.push(`tier ${tier} has no 808`);
      if (tier < 2 && ev.some((e) => e.type === "808")) bad.push(`tier ${tier} already has 808s`);
      if (tier >= 3 && !ev.some((e) => e.type === "snare" && e.step === 8)) bad.push(`tier ${tier} bar ${bar}: no snare on beat 3`);
      if (tier >= 4 && !ev.some((e) => e.roll)) bad.push(`tier ${tier}: no hi-hat rolls`);
    }
    counts.push(n);
  }
  for (let i = 1; i < counts.length; i++) if (counts[i] <= counts[i - 1]) bad.push(`tier ${i + 1} is not denser than tier ${i} (${counts})`);
  const slides = [0, 1, 2, 3].flatMap((b) => G.drillPattern(6, b)).filter((e) => e.type === "808" && e.slideTo !== undefined);
  if (slides.length < 4) bad.push(`only ${slides.length} sliding 808s in a 4-bar loop`);
  if (Math.abs(D.step - 60 / 142 / 4) > 1e-12) bad.push("tempo is not 142 BPM");
  if (bad.length) fail("drill: " + bad.slice(0, 4).join("; "));
  else ok(`drill: silent at heat 0, events per 4 bars by tier ${counts.join(" < ")}, every 808 in 43.7-58.3 Hz, F minor, ${slides.length} slides, 142 BPM`);
}

// ---------------------------------------------------------------------------
// 2b. the mixer model and the physics, as data (no browser)
// ---------------------------------------------------------------------------
require(path.resolve("viewer/shared/gridfall_mixer.js"));
const MX = globalThis.GFMixer;
{
  // K-weighting: the any-rate design must reproduce ITU-R BS.1770's published
  // 48 kHz coefficients
  const kw = G.kWeighting(48000);
  const ref = { sb: [1.53512485958697, -2.69169618940638, 1.19839281085285], sa: [1, -1.69065929318241, 0.73248077421585],
                hb: [1, -2, 1], ha: [1, -1.99004745483398, 0.99007225036621] };
  let kErr = 0;
  [[kw.shelf.b, ref.sb], [kw.shelf.a, ref.sa], [kw.hp.b, ref.hb], [kw.hp.a, ref.ha]].forEach(([a, b]) => a.forEach((v, i) => { kErr = Math.max(kErr, Math.abs(v - b[i])); }));
  // the same filter at 44.1 kHz: the response matches the 48 kHz one
  const magDb = (c, f, fs) => { const w = 2 * Math.PI * f / fs, re = (b) => [b[0] + b[1] * Math.cos(w) + b[2] * Math.cos(2 * w), -b[1] * Math.sin(w) - b[2] * Math.sin(2 * w)];
    const n = re(c.b), d = re(c.a); return 10 * Math.log10((n[0] ** 2 + n[1] ** 2) / (d[0] ** 2 + d[1] ** 2)); };
  const kw44 = G.kWeighting(44100);
  let kRate = 0;
  for (const f of [20, 50, 100, 500, 1000, 1700, 3000, 6000, 10000]) kRate = Math.max(kRate, Math.abs(magDb(kw.shelf, f, 48000) + magDb(kw.hp, f, 48000) - magDb(kw44.shelf, f, 44100) - magDb(kw44.hp, f, 44100)));
  const sec = kw.sections;
  if (kErr > 1e-8) fail(`K-weighting coefficients differ from BS.1770 at 48 kHz by ${kErr.toExponential(2)}`);
  else if (kRate > 0.05) fail(`K-weighting at 44.1 kHz differs from 48 kHz by ${kRate.toFixed(3)} dB`);
  else ok(`loudness: K-weighting taken back from BS.1770's 48 kHz biquads to analogue sections (shelf ${sec.shelf.f0.toFixed(1)} Hz, Q ${sec.shelf.Q.toFixed(4)}, +${(20 * Math.log10(sec.shelf.Vh)).toFixed(2)} dB; RLB ${sec.hp.f0.toFixed(2)} Hz, Q ${sec.hp.Q.toFixed(4)}) and re-designed: 48 kHz comes back within ${kErr.toExponential(1)}, 44.1 kHz matches within ${kRate.toFixed(3)} dB to 10 kHz`);

  // Mach cone: the closed form must be the earliest shock arrival found by
  // brute force over every emission point on the trajectory
  const brute = (o, u, v, L) => { let best = Infinity, bs = 0; for (let s = 0; s <= 400; s += 0.001) { const p = [o[0] + u[0] * s, o[1] + u[1] * s, o[2] + u[2] * s]; const t = s / v + Math.hypot(L[0] - p[0], L[1] - p[1], L[2] - p[2]) / 343; if (t < best) { best = t; bs = s; } } return { t: best, s: bs }; };
  let machBad = [], machN = 0;
  for (const [L, v] of [[[80, 1.6, 2], 900], [[30, 2.5, -1.2], 830], [[120, 1.6, 6], 1600], [[25, 1.6, 0.6], 390]]) {
    const mc = G.machCrack([0, 1.5, 0], [1, 0, 0], v, L, 400), b = brute([0, 1.5, 0], [1, 0, 0], v, L);
    if (!mc || Math.abs(mc.t - b.t) > 2e-6 || Math.abs(mc.s - b.s) > 0.01) machBad.push(`${v} m/s at ${L}: ${mc && mc.t} vs ${b.t}`);
    else if (!(mc.t < mc.blastT)) machBad.push(`${v} m/s: crack ${mc.t} after blast ${mc.blastT}`);
    machN++;
  }
  if (G.machCrack([0, 1.5, 0], [1, 0, 0], 300, [80, 1.6, 2], 400)) machBad.push("a 300 m/s round cracks");
  if (G.machCrack([0, 1.5, 0], [1, 0, 0], 900, [-20, 1.6, 0], 400)) machBad.push("a listener behind the muzzle hears a crack");
  const wn = G.whitham(900 / 343, 0.0057, 0.023, 2);
  if (!(wn.T > 8e-5 && wn.T < 3e-4 && wn.P > 200 && wn.P < 2000)) machBad.push(`Whitham 5.56 at 2 m: ${wn.T} s, ${wn.P} Pa`);
  if (machBad.length) fail("crack geometry: " + machBad.join("; "));
  else ok(`crack geometry: Mach-cone arrival equals the brute-force earliest shock in ${machN} cases (crack before blast downrange), none for 300 m/s or behind the muzzle; 5.56 N-wave ${(wn.T * 1e6).toFixed(0)} us, ${wn.P.toFixed(0)} Pa at 2 m (Whitham)`);

  // ISO 9613-1 air absorption (20 C, 70 % RH) at the table points
  const air = [G.airDb(1000, 1000), G.airDb(4000, 1000), G.airDb(8000, 1000), G.airCutoff(100, 3)];
  if (Math.abs(air[0] - 5.0) > 1e-9 || Math.abs(air[1] - 22.9) > 1e-9 || Math.abs(air[2] - 76.6) > 1e-9 || !(air[3] > 3000 && air[3] < 8000))
    fail(`air absorption table/cutoff wrong: ${air}`);
  else ok(`air absorption: ISO 9613-1 5.0 / 22.9 / 76.6 dB/km at 1 / 4 / 8 kHz; 100 m of air loses 3 dB at ${air[3].toFixed(0)} Hz`);

  // weapon map: every kind and every studio weapon has a profile
  const live = ["9mm-suppressed", "smg-9", "45-sidearm", "12ga-breacher", "40mm-gl", "interceptor-minigun", "apc-autocannon", "tank-120mm", "apache-rockets"];
  const miss = live.filter((id) => !G.WEAPONS[G.LIVE_WEAPON_PROFILE[id]]).concat([1, 2, 3, 4, 14].filter((k) => !G.WEAPONS[G.KIND_WEAPON[k]]).map((k) => "kind " + k));
  const sub = Object.values(G.WEAPONS).filter((w) => w.v > 0 && w.v < 343).map((w) => w.id);
  if (miss.length) fail(`weapon profiles missing for ${miss.join(", ")}`);
  else if (sub.indexOf("pistol-9-suppressed") < 0 || sub.indexOf("pistol-45") < 0 || !(G.WEAPONS["carbine-556"].v > 850)) fail(`subsonic set wrong: ${sub}`);
  else ok(`weapons: ${Object.keys(G.WEAPONS).length} profiles cover the ${live.length} studio weapons and SOUND kinds 1-4/14; subsonic (no crack): ${sub.join(", ")}`);

  // mixer model: solo logic, OFF, presets, sanitising, JSON round trip
  const errs = [];
  const s0 = MX.defaults();
  s0.buses.weapons.solo = true;
  let R = MX.resolve(s0);
  if (R.strips.music.dryOn || R.strips.music.fxOn) errs.push("solo weapons leaves music on");
  if (!R.strips.weapons.dryOn || !R.strips.reverb.dryOn || !R.strips.lfe.dryOn) errs.push("solo weapons silences weapons or its solo-safe returns");
  s0.buses.weapons.solo = false; s0.buses.reverb.solo = true;
  R = MX.resolve(s0);
  if (R.strips.weapons.dryOn || !R.strips.weapons.fxOn || !R.strips.reverb.dryOn || R.strips.lfe.dryOn) errs.push("soloing the reverb return is not an upstream solo");
  if (MX.resolve(MX.preset("Music off")).strips.music.faderDb !== -Infinity) errs.push("the Music off preset does not switch music OFF");
  const night = MX.resolve(MX.preset("Night")), def = MX.resolve(MX.defaults());
  if (!(night.strips.weapons.comp.ratio > def.strips.weapons.comp.ratio && night.ceilingDb < def.ceilingDb)) errs.push("Night is not more compressed than Default");
  const man = MX.defaults(); man.buses.music.mode = "manual"; man.buses.music.eq.lowDb = -9;
  if (MX.resolve(man).strips.music.auto || MX.resolve(man).strips.music.eq.lowDb !== -9) errs.push("MANUAL does not override AUTO");
  const off = MX.defaults(); off.buses.music.faderDb = -Infinity; off.buses.voice.pan = 0.4;
  const back = MX.fromJSON(MX.toJSON(off));
  if (back.buses.music.faderDb !== -Infinity || back.buses.voice.pan !== 0.4) errs.push("JSON round trip loses OFF or pan");
  const junk = MX.sanitize({ buses: { music: { faderDb: "loud", pan: 9, comp: { ratio: 400 } } }, output: "11.2", ceilingDb: 5 });
  if (junk.buses.music.faderDb !== MX.FLAT_DB.music || junk.buses.music.pan !== 1 || junk.buses.music.comp.ratio !== 20 || junk.output !== "auto" || junk.ceilingDb !== 0)
    errs.push("sanitize lets bad values through " + JSON.stringify(junk.buses.music));
  for (const db of [-60, -24, -6, 0, 3, 6]) if (Math.abs(MX.faderDb(MX.faderPos(db)) - db) > 1e-9) errs.push(`fader law not invertible at ${db} dB`);
  if (MX.faderDb(0) !== -Infinity) errs.push("the fader has no OFF at the bottom");
  const throwing = { getItem() { throw new Error("blocked"); }, setItem() { throw new Error("blocked"); } };
  if (MX.store.load(() => { throw new Error("SecurityError"); }) !== null || MX.store.save(MX.defaults(), throwing) !== false) errs.push("storage errors escape");
  const mem = {}, memSt = { getItem: (k) => (k in mem ? mem[k] : null), setItem: (k, v) => { mem[k] = String(v); } };
  off.buses.ui.solo = true; off.buses.ambient.mute = true;
  MX.store.save(off, memSt);
  const ld = MX.store.load(memSt);
  if (!ld || ld.buses.music.faderDb !== -Infinity) errs.push("store round trip failed");
  else if (ld.buses.ui.solo || /"solo":true/.test(mem[MX.KEY]) || !ld.buses.ambient.mute) errs.push("a solo was stored (or a mute lost)");
  if (errs.length) fail("mixer model: " + errs.join("; "));
  else ok(`mixer model: DAW solo (reverb/LFE solo-safe, upstream solo on a return), OFF survives JSON, presets ${MX.PRESET_NAMES.join(" / ")}, MANUAL overrides AUTO, mute stored but solo never, sanitised storage that never throws`);

  // loudness meter: the histogram's integrated value vs brute-force gating
  // of every block, and its cost after an hour of program
  {
    let seed = 7; const rnd = () => { seed = (seed * 1664525 + 1013904223) >>> 0; return seed / 4294967296; };
    const Lh = MX.createLoudness(48000), subs = [];
    const lufs = (ms) => (ms > 0 ? -0.691 + 10 * Math.log10(ms) : -Infinity);
    for (let i = 0; i < 36000; i++) { const lv = rnd() < 0.2 ? -80 : -38 + 26 * rnd(); const ms = Math.pow(10, (lv + 0.691) / 10); Lh.push(ms, 4800, 48000); subs.push(ms); }
    const brute = (from) => { const b = []; for (let i = Math.max(3, from + 3); i < subs.length; i++) b.push((subs[i] + subs[i - 1] + subs[i - 2] + subs[i - 3]) / 4);
      const a = b.filter((z) => lufs(z) > -70); const rel = lufs(a.reduce((x, y) => x + y, 0) / a.length) - 10; const g = a.filter((z) => lufs(z) > rel); return lufs(g.reduce((x, y) => x + y, 0) / g.length); };
    const t0 = process.hrtime.bigint();
    for (let i = 0; i < 60; i++) { Lh.integrated(); Lh.longTerm(); }
    const ms = Number(process.hrtime.bigint() - t0) / 1e6 / 60;
    const di = Math.abs(Lh.integrated() - brute(0)), dl = Math.abs(Lh.longTerm() - brute(subs.length - 300));
    if (di > 0.05 || dl > 1e-9 || ms > 1.0) fail(`loudness meter: integrated off by ${di.toFixed(3)} LU, long-term by ${dl}, ${ms.toFixed(3)} ms per read after 1 h`);
    else ok(`loudness meter: after 1 h of program the histogram's integrated loudness is within ${di.toFixed(3)} LU of gating every block by brute force (long-term exact), ${ms.toFixed(3)} ms per read (integrated + 30 s long-term)`);
  }

  // the loudness rider, on an engine whose taps report a set program level
  {
    const run = (faderDb, prog, secs) => {
      let tNow = 0;
      const msOf = (lv) => Math.pow(10, (lv + 0.691) / 10);
      const E = { ctx: { sampleRate: 48000, currentTime: 0, destination: { maxChannelCount: 2 } }, muted: false, output: { id: "stereo", note: "", height: "" },
                  mix: { apply() {}, setAutoGain() {}, status() { return null; } } };
      let lp = 0, lo = 0;
      E.loudProg = { read() { const f = Math.round((tNow - lp) * 48000); lp = tNow; return { ms: msOf(prog(tNow)), frames: f }; } };
      E.loud = { read() { const f = Math.round((tNow - lo) * 48000); lo = tNow; return { ms: msOf(prog(tNow) + faderDb), frames: f }; } };
      const C = MX.createController({ engine: () => E, storage: () => null });
      C.setMaster({ faderDb }, { save: false });
      let maxG = -99; const at = {};
      for (let i = 1; i <= secs * 60; i++) { tNow = i / 60; E.ctx.currentTime = tNow; C.tick(1 / 60); maxG = Math.max(maxG, C.autoGainDb); if (i % 60 === 0) at[i / 60] = C.autoGainDb; }
      return { final: C.autoGainDb, maxG, at };
    };
    const a = run(0, () => -27, 60), b = run(-6, () => -27, 60);
    const drop = run(0, (t) => (t < 50 ? -27 : -30), 140);
    const wake = run(0, (t) => (t < 60 ? -36 : -16), 64);
    const bad = [];
    if (Math.abs(a.final - 3) > 0.05 || Math.abs(a.final - b.final) > 1e-9) bad.push(`target -24 vs program -27: ${a.final.toFixed(2)} dB, ${b.final.toFixed(2)} dB with the master fader at -6`);
    if (drop.maxG > 6 + 1e-9 || Math.abs(drop.final - 6) > 0.1 || drop.maxG > drop.final + 1e-6) bad.push(`after a 3 dB drop: max ${drop.maxG.toFixed(2)}, final ${drop.final.toFixed(2)}`);
    if (!(wake.at[60] > 5.5) || !(wake.at[62] < 1.5) || !(wake.at[64] < -1)) bad.push(`quiet then loud: ${JSON.stringify([wake.at[60], wake.at[61], wake.at[62], wake.at[64]])}`);
    if (bad.length) fail("loudness rider: " + bad.join("; "));
    else ok(`loudness rider: feed-forward on the program before the master fader - program -27 LUFS rides to +${a.final.toFixed(2)} dB with the master fader at 0 or -6 dB (the player's volume is not undone); a 3 dB drop settles at +${drop.final.toFixed(2)} with no overshoot; after 60 s of quiet (+${wake.at[60].toFixed(1)} dB) a -16 LUFS firefight brings it to ${wake.at[62] >= 0 ? "+" : ""}${wake.at[62].toFixed(1)} dB within 2 s and ${wake.at[64].toFixed(1)} dB within 4 s`);
  }
}

// ---------------------------------------------------------------------------
// 3 + 4. render in Chromium
// ---------------------------------------------------------------------------
const ANALYSIS = `
window.__ana = {
  rms(x, a, b) { a = Math.max(0, a | 0); b = Math.min(x.length, b | 0); let s = 0; for (let i = a; i < b; i++) s += x[i] * x[i]; return Math.sqrt(s / Math.max(1, b - a)); },
  db(v) { return 20 * Math.log10(Math.max(1e-12, v)); },
  goertzel(x, a, b, f, sr) {
    a = Math.max(0, a | 0); b = Math.min(x.length, b | 0);
    const w = 2 * Math.PI * f / sr, c = 2 * Math.cos(w); let s1 = 0, s2 = 0;
    for (let i = a; i < b; i++) { const s0 = x[i] + c * s1 - s2; s2 = s1; s1 = s0; }
    return (s1 * s1 + s2 * s2 - c * s1 * s2) / Math.max(1, (b - a) * (b - a));
  },
  domFreq(x, a, b, sr, lo, hi) { let best = lo, bp = -1; for (let f = lo; f <= hi; f += 0.5) { const p = this.goertzel(x, a, b, f, sr); if (p > bp) { bp = p; best = f; } } return best; },
  zcFreq(x, a, b, sr) { let n = 0; for (let i = Math.max(1, a | 0); i < Math.min(x.length, b | 0); i++) if ((x[i - 1] < 0) !== (x[i] < 0)) n++; return n / 2 / ((b - a) / sr); },
  envelope(x, sr, winS) { const w = Math.max(1, Math.round(winS * sr)), out = []; for (let i = 0; i + w <= x.length; i += w) out.push(this.rms(x, i, i + w)); return out; },
  onsets(env, ratio, floor) { const out = []; let armed = true; for (let i = 1; i < env.length; i++) { if (armed && env[i] > floor && env[i] > env[i - 1] * ratio) { out.push(i); armed = false; } else if (env[i] < env[i - 1]) armed = true; } return out; },
  firstAbove(x, level, from) { for (let i = from | 0; i < x.length; i++) if (Math.abs(x[i]) > level) return i; return -1; },
  // RMS of x[a..b) through an RBJ high-pass at lo and low-pass at hi (a
  // 20 ms pre-roll settles the filters) - a band level for broadband sounds
  band(x, a, b, sr, lo, hi) {
    const biq = (type, f) => {
      const w = 2 * Math.PI * f / sr, cs = Math.cos(w), al = Math.sin(w) / (2 * 0.7071);
      const b0 = type === "lp" ? (1 - cs) / 2 : (1 + cs) / 2, b1 = type === "lp" ? 1 - cs : -(1 + cs), a0 = 1 + al;
      return { b0: b0 / a0, b1: b1 / a0, b2: b0 / a0, a1: -2 * cs / a0, a2: (1 - al) / a0, x1: 0, x2: 0, y1: 0, y2: 0 };
    };
    const fs = [];
    if (lo > 0) fs.push(biq("hp", lo), biq("hp", lo));
    if (hi < sr / 2) fs.push(biq("lp", hi), biq("lp", hi));
    const start = Math.max(0, (a | 0) - Math.round(0.02 * sr)), end = Math.min(x.length, b | 0);
    let s = 0, n = 0;
    for (let i = start; i < end; i++) {
      let v = x[i];
      for (const f of fs) { const y = f.b0 * v + f.b1 * f.x1 + f.b2 * f.x2 - f.a1 * f.y1 - f.a2 * f.y2; f.x2 = f.x1; f.x1 = v; f.y2 = f.y1; f.y1 = y; v = y; }
      if (i >= a) { s += v * v; n++; }
    }
    return Math.sqrt(s / Math.max(1, n));
  },
};`;

(async () => {
  let chromium;
  try { ({ chromium } = require("playwright")); }
  catch (e) {
    console.log("SKIP audio render: playwright is not installed (parity + drill data verified, rendered samples NOT)");
    process.exit(failures ? 1 : 2);
  }
  const target = path.resolve(file);
  if (!fs.existsSync(target)) { fail("missing " + target); process.exit(1); }
  const browser = await chromium.launch({
    args: ["--no-sandbox", "--disable-gpu-sandbox", "--use-gl=angle", "--use-angle=swiftshader",
           "--enable-unsafe-swiftshader", "--allow-file-access-from-files", "--autoplay-policy=no-user-gesture-required"],
  });
  const mainCtx = await browser.newContext({ viewport: { width: 1280, height: 720 } });
  const page = await mainCtx.newPage();
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.message));
  await page.goto("file://" + target, { waitUntil: "load" });
  await page.waitForFunction("window.__studioReady === true", { timeout: 30000 });
  await page.addScriptTag({ content: ANALYSIS });

  const R = await page.evaluate(async () => {
    const G = window.GFAudio, A = window.GFAcoustics, X = window.__ana, S = A.SOUND;
    const out = {};
    const sr = 48000;
    const ground = A.makeWorld([[-40, -1, -40, 40, 0, 40, 4, 1]]);
    const cueAt = (kind, d, extra) => Object.assign(A.cue(ground, kind, [d, 1.5, 0], [0, 1.6, 0]), { pos: null }, extra || {});
    const render = (seconds, channels, fn, opts) => G.renderOffline(OfflineAudioContext, seconds, channels, fn, opts);
    const ch = (r, i) => r.buf.getChannelData(i);

    // ---- graph ----
    {
      const r = await render(0.05, 6, () => {});
      const g = r.E.graph();
      const names = new Set(g.nodes.map((n) => n.name));
      const lfeToMerger = g.edges.some((e) => e[0] === "lfe_lowpass_b" && e[1] === "lfe_limiter") &&
                          g.edges.some((e) => e[0] === "lfe_limiter_makeup" && e[1] === "merger_5_1" && e[2] === 3);
      const mains = g.edges.some((e) => e[0] === "mains_split" && e[1] === "merger_5_1" && e[2] === 0) &&
                    g.edges.some((e) => e[0] === "mains_split" && e[1] === "merger_5_1" && e[2] === 1);
      const s = await render(0.05, 2, () => {});
      const gs = s.E.graph();
      out.graph = { surround: g.surround, channels: g.channels, lfeToMerger, mains,
                    has: ["master", "limiter", "sfx", "ambient", "music", "reverb_return", "lfe", "lfe_highpass", "lfe_lowpass_a", "lfe_lowpass_b"].every((n) => names.has(n)),
                    rooms: g.rooms, lfeCut: g.lfeCutoffHz, lfeHigh: g.lfeHighpassHz,
                    stereoFold: !gs.surround && gs.edges.some((e) => e[0] === "lfe_lowpass_b" && e[1] === "limiter"),
                    convolvers: g.nodes.filter((n) => n.kind === "convolver").length };
    }
    // the limiter's look-ahead delays the mains: measure it once with a snap
    let lat = 0;
    {
      const r = await render(0.2, 2, (E) => { E.play(Object.assign(cueAt(S.Snap, 1), { gain: 0.5, rt60: 0.15 }), 0.05); });
      lat = X.firstAbove(ch(r, 0), 1e-4, 0) / sr - 0.05;
      out.latencyMs = lat * 1000;
    }
    // ---- gunshot: crack, sub, reverb ----
    {
      const c = cueAt(S.Gunshot, 2);
      const r = await render(1.2, 6, (E) => { E.play(Object.assign({}, c, { gain: 0.5 }), 0.1); });
      const m = ch(r, 0), l = ch(r, 3);
      const t0 = Math.round((0.1 + lat) * sr);
      const peakAt = (() => { let b = 0, bi = 0; for (let i = t0; i < t0 + 0.1 * sr; i++) if (Math.abs(m[i]) > b) { b = Math.abs(m[i]); bi = i; } return (bi - t0) / sr; })();
      out.gun = {
        peakMs: peakAt * 1000,
        crackDb: X.db(X.band(m, t0, t0 + 0.008 * sr, sr, 4000, 12000)) - X.db(X.band(m, t0 + 0.05 * sr, t0 + 0.058 * sr, sr, 4000, 12000)),
        lfeHz: X.domFreq(l, t0 + 0.08 * sr, t0 + 0.32 * sr, sr, 30, 90),
        lfeRms: X.rms(l, t0, t0 + 0.3 * sr),
        lfeHigh: X.goertzel(l, t0 + 0.02 * sr, t0 + 0.3 * sr, 1000, sr) / Math.max(1e-20, X.goertzel(l, t0 + 0.02 * sr, t0 + 0.3 * sr, 50, sr)),
        cueLfeHz: c.lfeHz,
      };
      // occlusion: the same shot through 30 dB of concrete's 500 Hz cutoff
      const open = await render(0.3, 2, (E) => { E.play(Object.assign({}, c, { gain: 0.3, lowpass: 20000, rt60: 0.15 }), 0.0); });
      const shut = await render(0.3, 2, (E) => { E.play(Object.assign({}, c, { gain: 0.3, lowpass: 500, rt60: 0.15 }), 0.0); });
      out.occl = X.db(X.band(ch(shut, 0), 0, 0.1 * sr, sr, 4000, 8000)) - X.db(X.band(ch(open, 0), 0, 0.1 * sr, sr, 4000, 8000));
      // gain: 0.4 vs 0.1 is -12 dB
      const a = await render(0.4, 2, (E) => { E.play(Object.assign({}, c, { gain: 0.4, lfe: 0 }), 0.0); });
      const b = await render(0.4, 2, (E) => { E.play(Object.assign({}, c, { gain: 0.1, lfe: 0 }), 0.0); });
      out.gainDb = X.db(X.rms(ch(b, 0), 0, 0.3 * sr)) - X.db(X.rms(ch(a, 0), 0, 0.3 * sr));
      // reverb: a 3 s room vs a 0.3 s room, measured 0.5-0.9 s after the shot
      const dry = await render(1.2, 2, (E) => { E.play(Object.assign({}, c, { gain: 0.4, lfe: 0, rt60: 0.3 }), 0.0); });
      const hall = await render(1.2, 2, (E) => { E.play(Object.assign({}, c, { gain: 0.4, lfe: 0, rt60: 3.0 }), 0.0); });
      out.tailDb = X.db(X.rms(ch(hall, 0), 0.5 * sr, 0.9 * sr)) - X.db(X.rms(ch(dry, 0), 0.5 * sr, 0.9 * sr));
      // suppressed: no crack, almost no sub
      const sup = cueAt(S.Suppressed, 2);
      const s = await render(0.6, 6, (E) => { E.play(Object.assign({}, sup, { gain: 0.5 }), 0.1); });
      out.sup = {
        lfeDb: X.db(X.rms(ch(s, 3), t0, t0 + 0.3 * sr)) - X.db(out.gun.lfeRms),
        crackDb: X.db(X.band(ch(s, 0), t0, t0 + 0.008 * sr, sr, 4000, 12000)) - X.db(X.band(m, t0, t0 + 0.008 * sr, sr, 4000, 12000)),
      };
    }
    // ---- snap, casing, radio, rotor, heartbeat ----
    {
      const snap = await render(0.3, 2, (E) => { E.play(Object.assign(cueAt(S.Snap, 1), { gain: 0.5, rt60: 0.15 }), 0.05); });
      const x = ch(snap, 0), a0 = (0.05 + lat) * sr;
      const total = X.rms(x, a0, a0 + 0.2 * sr) ** 2 * 0.2 * sr, early = X.rms(x, a0, a0 + 0.015 * sr) ** 2 * 0.015 * sr;
      out.snap = { early: early / Math.max(1e-20, total), hf: X.db(X.band(x, a0, a0 + 0.01 * sr, sr, 3000, 16000)) - X.db(X.band(x, a0, a0 + 0.01 * sr, sr, 60, 400)) };

      const cas = await render(0.4, 2, (E) => { E.play(Object.assign(cueAt(S.Casing, 1), { gain: 0.8, rt60: 0.15, delay: 0 }), 0.02); });
      const env = X.envelope(ch(cas, 0), sr, 0.004);
      out.casing = { onsets: X.onsets(env, 3, 0.002).length, peak: X.domFreq(ch(cas, 0), 0.02 * sr, 0.07 * sr, sr, 500, 6000) };

      const rad = await render(1.1, 2, (E) => { E.play(Object.assign(cueAt(S.Radio, 1), { gain: 0.8, rt60: 0.15 }), 0.0); });
      const rx = ch(rad, 0), bandP = (f) => X.goertzel(rx, 0.05 * sr, 0.85 * sr, f, sr);
      out.radio = { inBand: X.db((bandP(800) + bandP(1500) + bandP(2500)) / 3), outBand: X.db((bandP(80) + bandP(7000) + bandP(11000)) / 3) };

      const rot = await render(0.7, 2, (E) => { E.play(Object.assign(cueAt(S.Rotor, 5), { gain: 0.8, rt60: 0.15, lfe: 0 }), 0.0); });
      const renv = X.envelope(ch(rot, 0), sr, 0.002).slice(50, 250);       // 0.1 .. 0.5 s
      const mean = renv.reduce((p, v) => p + v, 0) / renv.length;
      let bestLag = 0, best = -1e9;
      for (let lag = 15; lag <= 45; lag++) { let s = 0; for (let i = 0; i + lag < renv.length; i++) s += (renv[i] - mean) * (renv[i + lag] - mean); if (s > best) { best = s; bestLag = lag; } }
      out.rotor = { periodMs: bestLag * 2 };

      const hb = await render(0.6, 6, (E) => { E.play(Object.assign(cueAt(S.Heartbeat, 0.5), { gain: 0.6, rt60: 0.15 }), 0.05); });
      const lx = ch(hb, 3);
      const lenv = X.envelope(lx, sr, 0.005);
      out.heart = { onsets: X.onsets(lenv, 2.5, 0.01).map((i) => i * 5), hz: X.domFreq(lx, 0.06 * sr, 0.15 * sr, sr, 30, 90) };
    }
    // ---- hitstop: rain bed ducks -24 dB for 120 ms, then the collapse lands ----
    {
      const c = cueAt(S.Collapse, 3);
      const emit = 0.5;
      const r = await render(1.2, 2, (E) => { E.startAmbient(0); E.play(Object.assign({}, c, { pos: null }), emit); });
      const x = ch(r, 0);
      const e0 = emit + lat;
      const before = X.rms(x, 0.3 * sr, 0.48 * sr), during = X.rms(x, (e0 + 0.01) * sr, (e0 + 0.11) * sr);
      const slamAt = X.firstAbove(x, Math.max(6 * during, 0.02), (e0 + 0.005) * sr) / sr - e0;
      out.duck = { db: X.db(during) - X.db(before), slamMs: slamAt * 1000, ducks: r.E.ducks };
    }
    // ---- the drill beat ----
    {
      const step = G.DRILL.step, bar = G.DRILL.bar;
      const t6 = await render(bar * 2 + 0.6, 6, (E) => ({ ev: E.drill.scheduleBar(0, 0.1, 6).concat(E.drill.scheduleBar(1, 0.1 + bar, 6)) }));
      const t2 = await render(bar * 2 + 0.6, 6, (E) => ({ ev: E.drill.scheduleBar(0, 0.1, 2).concat(E.drill.scheduleBar(1, 0.1 + bar, 2)) }));
      const t0 = await render(bar + 0.3, 6, (E) => ({ ev: E.drill.scheduleBar(0, 0.1, 0) }));
      const lfe6 = ch(t6, 3), mains6 = ch(t6, 0);
      // every 808 note: dominant LFE frequency inside 40-60 Hz
      const notes = t6.info.ev.filter((e) => e.type === "808");
      const hz = notes.map((e) => X.domFreq(lfe6, (e.time + 0.04) * sr, (e.time + Math.min(e.dur * step * 0.5, 0.25)) * sr, sr, 30, 90));
      // the glide: frequency late in a sliding note vs early
      // (the glide holds the note to 40 % of its length and lands by 75 %)
      const sl = notes.find((e) => e.slideTo !== undefined && e.slideTo !== e.note && e.dur >= 3);
      const nl = sl ? sl.dur * step : 0;
      const f1 = sl ? X.domFreq(lfe6, (sl.time + 0.045) * sr, (sl.time + 0.4 * nl) * sr, sr, 30, 90) : 0;
      const f2 = sl ? X.domFreq(lfe6, (sl.time + 0.78 * nl) * sr, (sl.time + 0.99 * nl) * sr, sr, 30, 90) : 0;
      // hats: high-band onsets per tier
      // every scheduled closed hat must land as a 7-14 kHz burst: band level
      // 0-8 ms after the hit at least 6 dB over the 8 ms before it
      const hatHits = (r) => {
        const x = ch(r, 0), hats = r.info.ev.filter((e) => e.type === "hat");
        let heard = 0;
        for (const e of hats) {
          const a = (e.time + lat) * sr, w = 0.008 * sr;
          if (X.band(x, a, a + w, sr, 7000, 14000) > 2 * X.band(x, a - w, a - 0.001 * sr, sr, 7000, 14000)) heard++;
        }
        return { scheduled: hats.length, heard };
      };
      // the half-time snare: mid-band burst at step 8
      const sn = t6.info.ev.find((e) => e.type === "snare" && e.step === 8);
      const snAt = sn ? (sn.time + lat) * sr : 0;
      const snMid = sn ? (X.band(mains6, snAt, snAt + 0.04 * sr, sr, 1300, 2600) / Math.max(1e-10, X.band(mains6, snAt - 0.04 * sr, snAt - 0.002 * sr, sr, 1300, 2600))) ** 2 : 0;
      out.drill = { notes: notes.length, hzMin: Math.min(...hz), hzMax: Math.max(...hz), glide: f2 / Math.max(1e-9, f1), glideExpect: sl ? G.midiHz(sl.slideTo) / G.midiHz(sl.note) : 0,
                    hats6: hatHits(t6), hats2: hatHits(t2), silence: X.rms(ch(t0, 0), 0, ch(t0, 0).length) + X.rms(ch(t0, 3), 0, ch(t0, 3).length),
                    snareDb: 10 * Math.log10(Math.max(1e-12, snMid)) };
    }
    return out;
  });

  // ---- assertions ----
  const g = R.graph;
  if (!g.surround || g.channels !== 6 || !g.lfeToMerger || !g.mains || !g.has) fail(`5.1 graph wrong: ${JSON.stringify(g)}`);
  else if (g.convolvers !== 3 || !g.rooms.every((r) => r.seconds > 0)) fail(`room convolvers missing: ${JSON.stringify(g.rooms)}`);
  else if (!(g.lfeCut <= 120 && g.lfeHigh >= 20)) fail(`LFE band filters ${g.lfeHigh}-${g.lfeCut} Hz`);
  else if (!g.stereoFold) fail("stereo output does not fold the LFE into the mains");
  else ok(`graph: sfx/ambient/music/reverb -> limiter -> L/R of a 6-ch merger, LFE ${g.lfeHigh}-${g.lfeCut} Hz through its own limiter on channel 3, 3 rooms (${g.rooms.map((r) => r.rt60 + " s").join(", ")}); stereo folds LFE`);

  const gun = R.gun;
  if (!(gun.peakMs < 5)) fail(`gunshot peak ${gun.peakMs.toFixed(2)} ms after onset (crack missing)`);
  else if (!(gun.crackDb > 20)) fail(`gunshot crack only ${gun.crackDb.toFixed(1)} dB above the body in 4-12 kHz`);
  else if (!(gun.lfeHz >= 40 && gun.lfeHz <= 60) || !(gun.lfeRms > 0.02)) fail(`gunshot LFE ${gun.lfeHz} Hz, rms ${gun.lfeRms}`);
  else if (!(gun.lfeHigh < 1e-3)) fail(`LFE channel carries 1 kHz content (${gun.lfeHigh})`);
  else ok(`gunshot: peak ${gun.peakMs.toFixed(2)} ms, 4-12 kHz crack ${gun.crackDb.toFixed(0)} dB over the body 50 ms later, sub drop lands at ${gun.lfeHz} Hz on the LFE (cue says ${gun.cueLfeHz})`);
  if (!(R.occl < -20)) fail(`occlusion low-pass removes only ${(-R.occl).toFixed(1)} dB at 6 kHz`);
  else ok(`occlusion: a 500 Hz cutoff takes ${(-R.occl).toFixed(0)} dB off 6 kHz`);
  if (Math.abs(R.gainDb + 12.04) > 1.0) fail(`gain 0.1 vs 0.4 measured ${R.gainDb.toFixed(2)} dB (expected -12.04)`);
  else ok(`gain: 0.1 vs 0.4 renders ${R.gainDb.toFixed(2)} dB`);
  if (!(R.tailDb > 15)) fail(`3 s room tail only ${R.tailDb.toFixed(1)} dB above a 0.3 s room at 0.5-0.9 s`);
  else ok(`reverb: 0.5-0.9 s after the shot the 3 s room still rings while the 0.3 s room is gone (${R.tailDb.toFixed(0)} dB apart)`);
  if (!(R.sup.lfeDb < -12) || !(R.sup.crackDb < -10)) fail(`suppressed 9 mm: LFE ${R.sup.lfeDb.toFixed(1)} dB, crack ${R.sup.crackDb.toFixed(1)} dB vs the carbine`);
  else ok(`suppressed: ${(-R.sup.lfeDb).toFixed(0)} dB less sub and ${(-R.sup.crackDb).toFixed(0)} dB less crack than the carbine`);
  if (!(R.snap.early > 0.9) || !(R.snap.hf > 10)) fail(`snap: ${(R.snap.early * 100).toFixed(0)} % of energy in 15 ms, HF ${R.snap.hf.toFixed(1)} dB`);
  else ok(`snap: ${(R.snap.early * 100).toFixed(1)} % of its energy inside 15 ms, 8 kHz ${R.snap.hf.toFixed(0)} dB over 200 Hz`);
  if (!(R.casing.onsets >= 3) || !(R.casing.peak > 2500)) fail(`casing: ${R.casing.onsets} bounces, peak ${R.casing.peak} Hz`);
  else ok(`brass: ${R.casing.onsets} bounces, ring at ${R.casing.peak} Hz`);
  if (!(R.radio.inBand - R.radio.outBand > 15)) fail(`radio band only ${(R.radio.inBand - R.radio.outBand).toFixed(1)} dB above out-of-band`);
  else ok(`radio: 0.8-2.5 kHz ${(R.radio.inBand - R.radio.outBand).toFixed(0)} dB above 80 Hz / 7-11 kHz (telephone band)`);
  if (Math.abs(R.rotor.periodMs - 1000 / 18) > 8) fail(`rotor blade period ${R.rotor.periodMs} ms (expected ~55.6)`);
  else ok(`rotor: blade-pass modulation every ${R.rotor.periodMs} ms (18 Hz)`);
  const hb = R.heart.onsets;
  if (hb.length < 2 || Math.abs(hb[1] - hb[0] - 120) > 15 || Math.abs(R.heart.hz - 55) > 4) fail(`heartbeat: onsets ${hb}, ${R.heart.hz} Hz`);
  else ok(`heartbeat: lub-dub ${hb[1] - hb[0]} ms apart at ${R.heart.hz} Hz on the LFE`);
  if (Math.abs(R.duck.db + 24) > 2) fail(`hitstop duck measured ${R.duck.db.toFixed(1)} dB on the rain bed`);
  else if (!(R.duck.slamMs >= 117 && R.duck.slamMs <= 135)) fail(`collapse slam landed ${R.duck.slamMs.toFixed(1)} ms after emission (expected 120)`);
  else ok(`hitstop: rain bed ducked ${R.duck.db.toFixed(1)} dB, collapse slam lands ${R.duck.slamMs.toFixed(1)} ms after the failure`);
  const d = R.drill;
  if (!(d.notes >= 8) || !(d.hzMin >= 40 && d.hzMax <= 60)) fail(`drill 808s: ${d.notes} notes, ${d.hzMin}-${d.hzMax} Hz`);
  else if (!(Math.abs(d.glide - 1) > 0.08) || Math.abs(d.glide - d.glideExpect) > 0.06) fail(`808 glide ratio ${d.glide.toFixed(3)} (expected ${d.glideExpect.toFixed(3)})`);
  else if (!(d.hats6.scheduled > d.hats2.scheduled + 8) || d.hats6.heard < 0.9 * d.hats6.scheduled || d.hats2.heard < 0.9 * d.hats2.scheduled)
    fail(`hi-hats: heard ${d.hats2.heard}/${d.hats2.scheduled} at tier 2, ${d.hats6.heard}/${d.hats6.scheduled} at tier 6`);
  else if (!(d.silence < 1e-4)) fail(`heat 0 is not silent (rms ${d.silence})`);
  // (at heat 6 the step-7 stab chord is still ringing under the snare, so
  // the burst is measured against a full mix, not silence)
  else if (!(d.snareDb > 6)) fail(`no snare burst on beat 3 (${d.snareDb.toFixed(1)} dB)`);
  else ok(`drill: ${d.notes} 808s at ${d.hzMin}-${d.hzMax} Hz on the LFE, glide x${d.glide.toFixed(3)} (expected x${d.glideExpect.toFixed(3)}), hi-hats ${d.hats2.heard}/${d.hats2.scheduled} -> ${d.hats6.heard}/${d.hats6.scheduled} heard from heat 2 to 6, snare +${d.snareDb.toFixed(0)} dB on beat 3, silent at heat 0`);

  // ---- 5. the mixer, object-based 3D audio and gunfire, rendered ----
  const MXR = await page.evaluate(async () => {
    const G = window.GFAudio, A = window.GFAcoustics, X = window.__ana, MX = window.GFMixer, S = A.SOUND;
    const sr = 48000, out = {};
    const render = (seconds, channels, fn, opts) => G.renderOffline(OfflineAudioContext, seconds, channels, fn, opts);
    const mix = (mut) => { const s = MX.defaults(); if (mut) mut(s); return MX.resolve(s); };
    const chans = (b) => { const a = []; for (let c = 0; c < b.numberOfChannels; c++) a.push(b.getChannelData(c)); return a; };
    const peak = (b) => { let m = 0; for (const x of chans(b)) for (let i = 0; i < x.length; i++) { const v = Math.abs(x[i]); if (v > m) m = v; } return m; };
    const rmsAll = (b, t0, t1) => { let s = 0, n = 0; for (const x of chans(b)) { const a = Math.round(t0 * sr), e = Math.min(x.length, Math.round(t1 * sr)); for (let i = a; i < e; i++) { s += x[i] * x[i]; n++; } } return Math.sqrt(s / Math.max(1, n)); };
    const nonZero = (b) => { let n = 0; for (const x of chans(b)) for (let i = 0; i < x.length; i++) if (x[i] !== 0) n++; return n; };
    const hash = (b) => { let h = 0x811C9DC5; for (const x of chans(b)) { const u = new Uint32Array(x.buffer, x.byteOffset, x.length); for (let i = 0; i < u.length; i++) h = Math.imul(h ^ u[i], 0x01000193) >>> 0; } return h; };
    const gun = (extra) => Object.assign({ kind: S.Gunshot, gain: 0.6, lowpass: 20000, rt60: 0.6, lfe: 0.8, lfeHz: 50, delay: 0, pos: null }, extra || {});
    const tone = (E, ctx, bus, hz, amp) => { const o = ctx.createOscillator(); o.frequency.value = hz; const g = ctx.createGain(); g.gain.value = amp; o.connect(g); g.connect(bus); o.start(0); return o; };

    // ---- bus graph ----
    {
      const r = await render(0.05, 6, () => {}, { mix: mix() });
      const g = r.E.graph(), names = new Set(g.nodes.map((n) => n.name)), e = (a, b) => g.edges.some((x) => x[0] === a && x[1] === b);
      const strips = G.BUS_IDS.filter((id) => id !== "lfe").every((id) => names.has(id + "_fader") && names.has(id + "_mute") && names.has(id + "_eq_low") &&
        names.has(id + "_eq_mid") && names.has(id + "_eq_high") && names.has(id + "_meter") && e(id + "_mute", "master"));
      out.graph = { buses: g.buses, strips, lfe: names.has("lfe_fader") && names.has("lfe_mute") && e("lfe_lowpass_b", "lfe_limiter") && e("lfe_limiter_makeup", "merger_5_1"),
                    prog: e("master", "loudness_prog_split") && g.nodes.filter((n) => n.name.startsWith("kweight_prog_shelf_")).length === 5,
                    master: e("master", "master_fader") && e("merger_5_1", "ceiling_pre") && e("ceiling_pre", "ceiling_clip") && e("ceiling_clip", "destination"),
                    loud: g.nodes.filter((n) => n.name.startsWith("kweight_shelf_")).length,
                    kinds: { gun: r.E.busFor(S.Gunshot), casing: r.E.busFor(S.Casing), snap: r.E.busFor(S.Snap), radio: r.E.busFor(S.Radio), collapse: r.E.busFor(S.Collapse) } };
    }
    // ---- routing + mute / solo: each source is heard with its bus soloed and
    // is digital silence with that bus muted (sends and LFE included) ----
    {
      const SRC = {
        weapons: (E) => { E.play(gun({ rt60: 1.2 }), 0.05); E.play({ kind: S.Casing, gain: 0.8, rt60: 0.3, delay: 0, pos: null }, 0.3); },
        voice: (E) => { E.play({ kind: S.Radio, gain: 0.8, rt60: 0.6, delay: 0, pos: null }, 0.05); },
        sfx: (E) => { E.play({ kind: S.Collapse, gain: 0.5, rt60: 1.0, lfe: 0.8, lfeHz: 45, delay: 0, pos: null }, 0.05); },
        music: (E) => { E.drill.scheduleBar(0, 0.05, 6); },
        ambient: (E) => { E.startAmbient(0); },
        ui: (E) => { E.playUi("confirm", 0.05); },
      };
      const rows = [];
      for (const bus of Object.keys(SRC)) {
        const solo = await render(0.9, 6, (E) => { SRC[bus](E); }, { mix: mix((s) => { s.buses[bus].solo = true; }) });
        const muted = await render(0.9, 6, (E) => { SRC[bus](E); }, { mix: mix((s) => { s.buses[bus].mute = true; }) });
        const other = await render(0.9, 6, (E) => { SRC[bus](E); }, { mix: mix((s) => { s.buses[bus === "weapons" ? "voice" : "weapons"].solo = true; }) });
        rows.push({ bus, soloRms: rmsAll(solo.buf, 0, 0.9), mutedNonZero: nonZero(muted.buf), otherSoloNonZero: nonZero(other.buf) });
      }
      out.routing = rows;
      // a soloed bus keeps its reverb (the return is solo-safe); muting the
      // return then takes the tail away
      const tail = (b) => rmsAll(b, 0.75, 1.15);
      const sw = await render(1.2, 2, (E) => { E.play(gun({ rt60: 3.0, lfe: 0 }), 0.05); }, { mix: mix((s) => { s.buses.weapons.solo = true; }) });
      const swr = await render(1.2, 2, (E) => { E.play(gun({ rt60: 3.0, lfe: 0 }), 0.05); }, { mix: mix((s) => { s.buses.weapons.solo = true; s.buses.reverb.mute = true; }) });
      out.soloSafe = { withReturn: tail(sw.buf), returnMuted: tail(swr.buf) };
      // fader at OFF on a bus is silence too
      const fo = await render(0.6, 2, (E) => { E.play(gun(), 0.05); }, { mix: mix((s) => { s.buses.weapons.faderDb = -Infinity; }) });
      out.weaponsOff = nonZero(fo.buf);
    }
    // ---- music OFF = digital silence on the music bus ----
    {
      const on = await render(0.8, 2, (E, ctx) => { tone(E, ctx, E.music, 220, 0.2); E.drill.scheduleBar(0, 0.05, 6); }, { mix: mix() });
      const offF = await render(0.8, 2, (E, ctx) => { tone(E, ctx, E.music, 220, 0.2); E.drill.scheduleBar(0, 0.05, 6); }, { mix: mix((s) => { s.buses.music.faderDb = -Infinity; }) });
      const offP = await render(0.8, 6, (E, ctx) => { tone(E, ctx, E.music, 220, 0.2); return { ev: E.drill.scheduleBar(0, 0.05, 6) }; }, { mix: MX.resolve(MX.preset("Music off")) });
      out.musicOff = { onRms: rmsAll(on.buf, 0.1, 0.7), faderNonZero: nonZero(offF.buf), presetNonZero: nonZero(offP.buf), events: offP.info.ev.length,
                       meter: offP.E.mix.status().buses.music.peakDb };
    }
    // ---- the limiter: 30 rifle shots at full level, every fader at +6 dB.
    // With the clipper bypassed the render shows what the limiters alone let
    // through, per channel (the LFE has its own); with it, nothing passes the
    // ceiling ----
    {
      const ceil = Math.pow(10, -1 / 20), res = [];
      const hot = mix((s) => { s.master.faderDb = 6; s.buses.weapons.faderDb = 6; s.buses.lfe.faderDb = 6; s.buses.reverb.faderDb = 6; });
      for (const [ch, output, near] of [[2, "stereo", false], [6, "5.1", false], [2, "headphones", true], [8, "7.1", false]]) {
        const one = async (bypass) => {
          const lims = [];
          const r = await render(3.0, ch, (E) => {
            if (bypass) E.setClipBypass(true);
            E.setListener([0, 1.6, 0], 0);
            for (let k = 0; k < 30; k++) E.play(gun({ gain: 1.0, lfe: 1.0, rt60: 1.2, pos: near ? [-0.3, 1.45, 0.45] : null, weapon: "carbine-556", dir: [0, 0, 1] }), 0.05 + k * 0.075);
          }, { mix: hot, output, suspend: [[0.6, (E) => lims.push(E.mix.status().master.limiterDb)], [1.5, (E) => lims.push(E.mix.status().master.limiterDb)]] });
          // the clipper's knee starts 0.3 dB under the ceiling: count the samples
          // the limiters leave above it (what the clipper would have to shape)
          const knee = Math.pow(10, -1.3 / 20);
          let inKnee = 0, total = 0;
          const per = chans(r.buf).map((x) => { let m = 0; for (let i = 0; i < x.length; i++) { const v = Math.abs(x[i]); if (v > m) m = v; if (v > knee) inKnee++; total++; } return 20 * Math.log10(Math.max(1e-12, m)); });
          return { per, peak: peak(r.buf), limiterDb: Math.min(...lims), rmsDb: 20 * Math.log10(rmsAll(r.buf, 0.1, 2.3)), kneeFrac: inKnee / total };
        };
        const pre = await one(true), fin = await one(false);
        res.push({ output, preDb: pre.per, preMaxDb: Math.max(...pre.per), lfePreDb: ch >= 6 ? pre.per[3] : null, kneeFrac: pre.kneeFrac, peakDb: 20 * Math.log10(fin.peak),
                   over: fin.peak > ceil + 1e-6, limiterDb: fin.limiterDb, rmsDb: fin.rmsDb });
      }
      out.limiter = res;
    }
    // ---- meters read each channel: a hard-panned sine reads its own level ----
    {
      const res = [];
      for (const [ch, output] of [[2, "stereo"], [6, "5.1"], [8, "7.1"]]) {
        const st = [];
        await render(0.5, ch, (E, ctx) => {
          // 0.5 into the master's right channel; 0.5 into the weapons bus's last
          // channel (left in stereo, SR in 5.1 / 7.1)
          const o = ctx.createOscillator(); o.frequency.value = 440; const g1 = ctx.createGain(); g1.gain.value = 0.5;
          const m = ctx.createChannelMerger(ch); o.connect(g1); g1.connect(m, 0, 1); m.connect(E.master); o.start(0);
          const o2 = ctx.createOscillator(); o2.frequency.value = 330; const g2 = ctx.createGain(); g2.gain.value = 0.5;
          const m2 = ctx.createChannelMerger(ch); o2.connect(g2); g2.connect(m2, 0, ch === 2 ? 0 : ch - 1); m2.connect(E.bus.weapons.in); o2.start(0);
        }, { mix: "flat", output, suspend: [[0.3, (E) => st.push(E.mix.status())]] });
        res.push({ output, master: st[0].master.peakDb, weapons: st[0].buses.weapons.peakDb, weaponsRms: st[0].buses.weapons.rmsDb,
                   expectWeapons: 20 * Math.log10(0.5) + G.BUS_DEFS.find((b) => b.id === "weapons").flat });
      }
      out.meters = res;
    }
    // ---- the supersonic crack: before the blast downrange, absent when subsonic ----
    {
      const shot = (weapon, L) => render(0.5, 2, (E) => {
        E.setListener(L, -Math.PI / 2);                                    // facing back up-range
        E.play({ kind: weapon === "pistol-9-suppressed" ? S.Suppressed : S.Gunshot, gain: 0.02, lowpass: 20000, rt60: 0.2, lfe: 0, delay: 0,
                 pos: [0, 1.5, 0], weapon, dir: [1, 0, 0], range: 400 }, 0.02);
        return { cue: E.lastCue };
      }, { mix: mix() });
      // onsets: first 1 ms window over a floor, then the next one after a gap
      // onsets in 1 ms windows: the first arrival over -60 dB re the peak,
      // then any window 8x over the loudest of the 10 ms before it (20 ms on)
      const onsets = (b) => {
        const x = b.getChannelData(0), w = 48, env = [];
        for (let i = 0; i + w <= x.length; i += w) env.push(X.rms(x, i, i + w));
        const peakE = Math.max(...env), on = [];
        const first = env.findIndex((v) => v > peakE * 1e-3);
        if (first < 0) return on;
        on.push(first);
        for (let i = first + 20; i < env.length; i++) {
          const prev = Math.max(...env.slice(i - 10, i));
          if (env[i] > 8 * prev && env[i] > peakE * 1e-3) { on.push(i); break; }
        }
        return on.map((i) => i / 1000);
      };
      const L = [80, 1.6, 2];
      const mc = G.machCrack([0, 1.5, 0], [1, 0, 0], 900, L, 400);
      const rifle = await shot("carbine-556", L);
      const sup = await shot("pistol-9-suppressed", L);
      const pre = (b, t) => rmsAll(b, 0, t);
      out.crack = { predicted: { crack: 0.02 + mc.t, blast: 0.02 + mc.blastT }, rifle: onsets(rifle.buf), sup: onsets(sup.buf),
                    rifleCue: rifle.info.cue.crack, supCue: sup.info.cue.crack,
                    supPre: pre(sup.buf, 0.02 + mc.blastT - 0.002), rifleLoud: rmsAll(rifle.buf, 0.02 + mc.t - 0.002, 0.02 + mc.t + 0.01) };
      const behind = await shot("carbine-556", [-20, 1.6, 1]);
      out.crack.behind = behind.info.cue.crack;
    }
    // ---- right of camera is heard on the right (HRTF, equal-power, 5.1) ----
    {
      const res = [];
      const side = (E, yaw, at) => { E.setListener([0, 1.6, 0], yaw); E.play({ kind: S.Radio, gain: 0.5, lowpass: 20000, rt60: 0.15, lfe: 0, delay: 0, pos: at }, 0.02); };
      // yaw 0: forward +Z, right = (-cos 0, 0, sin 0) = -X; yaw pi/2: forward +X, right = +Z
      const cases = [[0, [-6, 1.6, 0], "right"], [0, [6, 1.6, 0], "left"], [Math.PI / 2, [0, 1.6, 6], "right"], [Math.PI / 2, [0, 1.6, -6], "left"]];
      for (const [ch, output] of [[2, "headphones"], [2, "stereo"], [6, "5.1"]]) {
        for (const [yaw, at, want] of cases) {
          const r = await render(1.0, ch, (E) => side(E, yaw, at), { output });
          const Lr = X.rms(r.buf.getChannelData(0), 0.05 * sr, 0.9 * sr), Rr = X.rms(r.buf.getChannelData(1), 0.05 * sr, 0.9 * sr);
          let Ls = 0, Rs = 0;
          if (ch === 6) { Ls = X.rms(r.buf.getChannelData(4), 0.05 * sr, 0.9 * sr); Rs = X.rms(r.buf.getChannelData(5), 0.05 * sr, 0.9 * sr); }
          res.push({ output, yaw, want, db: X.db(Rr + Rs) - X.db(Lr + Ls) });
        }
      }
      out.side = res;
      // height: 7.1.4 puts an overhead object into the top layer; 5.1 folds it
      const up = (output, ch, at) => render(1.0, ch, (E) => side(E, 0, at), { output });
      const h12 = await up("7.1.4", 12, [0, 9, 3]), e12 = await up("7.1.4", 12, [0, 1.6, 6]), h6 = await up("5.1", 6, [0, 9, 3]);
      const topE = (b) => [8, 9, 10, 11].reduce((s, c) => s + X.rms(b.getChannelData(c), 0.05 * sr, 0.9 * sr), 0);
      const earE = (b, list) => list.reduce((s, c) => s + X.rms(b.getChannelData(c), 0.05 * sr, 0.9 * sr), 0);
      out.height = { topOverhead: topE(h12.buf), earOverhead: earE(h12.buf, [0, 1, 2, 4, 5, 6, 7]), topEar: topE(e12.buf), fold51: earE(h6.buf, [0, 1, 2, 4, 5]),
                     notes: [h12.E.output.height, h6.E.output.height] };
    }
    // ---- distance: later, darker; slapback off a wall outdoors ----
    {
      const at = (d, world) => render(1.0, 2, (E) => {
        E.setListener([0, 1.6, 0], Math.PI / 2);                            // facing +X, the shot straight ahead
        if (world) E.setWorld(world);
        E.play({ kind: S.Gunshot, gain: 0.05, lowpass: 20000, rt60: 0.2, lfe: 0, delay: 0, pos: [d, 1.5, 0], weapon: "carbine-556" }, 0.02);
        return { t: E.lastCue.t };
      }, { mix: mix() });
      const near = await at(5), far = await at(120);
      // 8 kHz +-500 Hz against 500 Hz +-100 Hz over the first 30 ms of the
      // blast (from its measured onset); gain 0.05 keeps the limiter out of it
      const bandPow = (x, a, n, lo, hi) => { let e = 0, k = 0; for (let f = lo; f <= hi; f += 25) { e += X.goertzel(x, a, a + n, f, sr); k++; } return e / k; };
      const tilt = (r) => { const x = r.buf.getChannelData(0), a = X.firstAbove(x, 1e-5, Math.floor(r.info.t * sr)), n = Math.round(0.03 * sr);
        return 10 * Math.log10(bandPow(x, a, n, 7500, 8500) / bandPow(x, a, n, 400, 600)); };
      const iso = (f) => G.airDb(f, 120) - G.airDb(f, 5);
      out.distance = { nearT: near.info.t - 0.02, farT: far.info.t - 0.02, nearTilt: tilt(near), farTilt: tilt(far), isoDb: iso(8000) - iso(500) };
      // the air chain itself, band by band, against the ISO table
      {
        const E = near.E, F = [1000, 2000, 3000, 4000, 5000, 6000, 8000, 10000];
        out.air = [];
        for (const d of [30, 120, 400]) {
          const f = new Float32Array(F), mag = new Float32Array(F.length), ph = new Float32Array(F.length), tot = new Float64Array(F.length);
          for (const n of E.airChain(d)) { n.getFrequencyResponse(f, mag, ph); for (let i = 0; i < F.length; i++) tot[i] += 20 * Math.log10(mag[i]); }
          F.forEach((fr, i) => out.air.push({ d, f: fr, chain: -tot[i], iso: G.airDb(fr, d) }));
        }
        // the LFE band: 25 Hz Butterworth high-pass and an 80 Hz LR4 (two
        // Butterworth low-passes). Web Audio reads a low/high-pass Q in dB, so a
        // linear Q passed straight through would make these peak, not cut.
        const LF = []; for (let fr = 15; fr <= 1000; fr *= 1.05) LF.push(fr); LF.push(80, 160);
        const lf = new Float32Array(LF), lm = new Float32Array(LF.length), lp = new Float32Array(LF.length), ltot = new Float64Array(LF.length);
        for (const n of [E.lfeHigh, E.lfeLow, E.lfeLow2]) { n.getFrequencyResponse(lf, lm, lp); for (let i = 0; i < LF.length; i++) ltot[i] += 20 * Math.log10(lm[i]); }
        out.lfeXo = { peakDb: Math.max(...ltot), at80: ltot[LF.length - 2], at160: ltot[LF.length - 1], at25: (() => { const h = new Float32Array([25]), m = new Float32Array(1), p = new Float32Array(1); E.lfeHigh.getFrequencyResponse(h, m, p); return 20 * Math.log10(m[0]); })() };
      }
      // ground plane + one concrete facade 30 m behind the shooter (the
      // listener stands 2 m in front): the image arrives (58 - 2) / 343 s later
      const w = A.makeWorld([[-200, -1, -200, 200, 0, 200, 4, 1], [-31, 0, -40, -30, 20, 40, 2, 1]]);
      const sb = await render(0.6, 2, (E) => {
        E.setWorld(w); E.setListener([2, 1.6, 0], -Math.PI / 2);
        E.play({ kind: S.Gunshot, gain: 0.5, lowpass: 20000, rt60: 0.15, lfe: 0, delay: 0, pos: [0, 1.5, 0], weapon: "carbine-556" }, 0.02);
        return { t: E.lastCue.t };
      }, { mix: mix() });
      const x = sb.buf.getChannelData(0), direct = Math.hypot(2, 0.1), img = Math.hypot(62, 0.1);
      const tEcho = X.firstAbove(x, 1e-4, Math.floor(sb.info.t * sr)) / sr + (img - direct) / 343;      // from the direct sound's measured onset
      out.slap = { predictedMs: (img - direct) / 343 * 1000, echoDb: X.db(X.rms(x, tEcho * sr, (tEcho + 0.004) * sr)) - X.db(X.rms(x, (tEcho - 0.02) * sr, (tEcho - 0.005) * sr)) };
    }
    // ---- brass on different floors ----
    {
      const cas = async (surface) => { const r = await render(0.6, 2, (E) => { E.play({ kind: S.Casing, gain: 0.8, rt60: 0.15, delay: 0, pos: null, surface, weapon: "carbine-556" }, 0.02); }, { mix: "flat" });
        const env = X.envelope(r.buf.getChannelData(0), sr, 0.004); return { bounces: X.onsets(env, 3, 0.002).length, plate: X.goertzel(r.buf.getChannelData(0), 0.02 * sr, 0.2 * sr, 640, sr) }; };
      out.brass = { steel: await cas(3), concrete: await cas(2), drywall: await cas(1) };
      const shell = await render(0.6, 2, (E) => { E.play({ kind: S.Casing, gain: 0.8, rt60: 0.15, delay: 0, pos: null, surface: 2, weapon: "shotgun-12" }, 0.02); }, { mix: "flat" });
      out.brass.hullHz = X.domFreq(shell.buf.getChannelData(0), 0.02 * sr, 0.05 * sr, sr, 500, 6000);
    }
    // ---- the automatic mix: a gunshot ducks the music and carves its
    // low-mids, visibly; a MANUAL music bus is left alone ----
    {
      const duck = async (manual) => {
        const st = [];
        const r = await render(0.8, 2, (E, ctx) => {
          tone(E, ctx, E.music, 220, 0.2);
          E.play(gun({ gain: 0.5, rt60: 0.15, lfe: 0, lowpass: 20000 }), 0.3);
        }, { mix: mix((s) => { if (manual) s.buses.music.mode = "manual"; }), suspend: [[0.42, (E) => st.push(E.mix.status())]] });
        const x = r.buf.getChannelData(0);
        return { before: X.db(Math.sqrt(X.goertzel(x, 0.1 * sr, 0.28 * sr, 220, sr))), during: X.db(Math.sqrt(X.goertzel(x, 0.45 * sr, 0.6 * sr, 220, sr))),
                 duckDb: st[0].buses.music.duckDb, eqDb: st[0].buses.music.autoEqDb, auto: st[0].buses.music.auto };
      };
      out.automix = { auto: await duck(false), manual: await duck(true) };
      // a shot she cannot hear (gain 0, or a guard's carbine 100 m away) and
      // a landing casing duck nothing
      const quiet = [];
      for (const c of [gun({ gain: 0 }), gun({ gain: 0.85 / 100, weapon: "carbine-556" }), { kind: S.Casing, gain: 0.12, rt60: 0.3, delay: 0, pos: null, surface: 2 }]) {
        const st = [];
        await render(0.6, 2, (E) => { E.play(c, 0.1); }, { mix: mix(), suspend: [[0.25, (E) => st.push(E.mix.status().buses.music)]] });
        quiet.push({ duckDb: st[0].duckDb, eqDb: st[0].autoEqDb });
      }
      out.automix.quiet = quiet;
      // cost: AudioParam automation calls per weapons voice, automix vs flat
      // (150 minigun shots 20 ms apart)
      const names = ["setValueAtTime", "linearRampToValueAtTime", "exponentialRampToValueAtTime", "setTargetAtTime", "setValueCurveAtTime", "cancelScheduledValues", "cancelAndHoldAtTime"];
      const orig = {}; let calls = 0;
      for (const n of names) { orig[n] = AudioParam.prototype[n]; AudioParam.prototype[n] = function (...a) { calls++; return orig[n].apply(this, a); }; }
      const cost = {};
      try {
        for (const m of ["flat", "auto"]) {
          calls = 0; let t0 = 0, t1 = 0;
          await render(3.5, 2, (E) => {
            t0 = performance.now();
            for (let k = 0; k < 150; k++) E.play(gun({ gain: 0.8, weapon: "minigun-762", pos: [3, 1.5, 4], lfe: 0.3 }), 0.05 + k * 0.02);
            t1 = performance.now();
          }, { mix: m === "flat" ? "flat" : mix(), output: "headphones" });
          cost[m] = { calls: calls / 150, ms: (t1 - t0) / 150 };
        }
      } finally { for (const n of names) AudioParam.prototype[n] = orig[n]; }
      out.automix.cost = cost;
    }
    // ---- the loudness rider on a real engine: a -27 LUFS program, the
    // controller ticking every 100 ms, the master fader at 0 and at -6 dB ----
    {
      const ride = async (faderDb) => {
        let C = null;
        const sus = Array.from({ length: 99 }, (_, i) => [(i + 1) * 0.1, () => { C.tick(0.1); }]);
        await render(10.0, 2, (E, ctx) => {
          C = MX.createController({ engine: () => E, storage: () => null });
          C.settings.master.faderDb = faderDb; C.apply();
          C.tick(0.016);
          const o = ctx.createOscillator(); o.frequency.value = 997; const g = ctx.createGain(); g.gain.value = 0.1 * Math.pow(10, -7 / 20);
          const m = ctx.createChannelMerger(2); o.connect(g); g.connect(m, 0, 0); g.connect(m, 0, 1); m.connect(E.master); o.start(0);
        }, { mix: "flat", suspend: sus });
        return { autoGainDb: C.autoGainDb, prog: C.prog.longTerm(), out: C.loud.shortTerm() };
      };
      out.rider = { a: await ride(0), b: await ride(-6) };
    }
    // ---- loudness meter: a -20 dBFS 997 Hz sine in L and R reads -20 LUFS;
    // 2 s of silence after it is gated out ----
    {
      const L = MX.createLoudness(sr);
      await render(6.0, 2, (E, ctx) => {
        const o = ctx.createOscillator(); o.frequency.value = 997; const g = ctx.createGain(); g.gain.value = 0.1;
        const m = ctx.createChannelMerger(2); o.connect(g); g.connect(m, 0, 0); g.connect(m, 0, 1); m.connect(E.master);
        o.start(0); o.stop(4.0);
        E.loud.read();
      }, { mix: "flat", suspend: Array.from({ length: 59 }, (_, i) => [(i + 1) * 128 * 37 / sr, (E) => { const r = E.loud.read(); L.push(r.ms, r.frames, sr); }]) });
      out.loudness = { integrated: L.integrated(), momentaryEnd: L.momentary(), seconds: L.seconds() };
    }
    // ---- repeatable: the same seed builds the same graph, bit for bit ----
    // Every node, connection, parameter value / automation event, buffer and
    // curve the engine hands the browser is logged and hashed. The rendered
    // samples are compared as well; they agree to the last bits of a float sum
    // (the browser adds the connections into one input in memory-address
    // order, and float addition is not associative).
    {
      const w = A.makeWorld([[-200, -1, -200, 200, 0, 200, 4, 1], [10, 0, -20, 11, 12, 20, 2, 1], [-9, 0, -20, -8, 12, 20, 3, 1]]);
      const scene = (E) => {
        E.setWorld(w); E.setListener([0, 1.6, 0], 0.4);
        E.startAmbient(0); E.drill.scheduleBar(0, 0.0, 6);
        for (let k = 0; k < 6; k++) E.play({ kind: S.Gunshot, gain: 0.7, lowpass: 20000, rt60: 0.8, lfe: 0.6, lfeHz: 50, delay: 0, pos: [-0.2, 1.5, 0.4], weapon: "smg-9", dir: [0.3, 0, 1], scale: 0.7 }, 0.1 + k * 0.066);
        E.play({ kind: S.Shotgun, gain: 0.4, lowpass: 4000, rt60: 1.4, lfe: 0.5, lfeHz: 46, delay: 0, pos: [6, 1.4, 9], weapon: "shotgun-12" }, 0.3);
        E.play({ kind: S.Casing, gain: 0.6, rt60: 0.3, delay: 0.35, pos: [0.4, 0.05, 0.2], surface: 3, weapon: "smg-9" }, 0.1);
        E.play({ kind: S.Radio, gain: 0.5, rt60: 0.6, delay: 0, pos: [3, 1.5, 4] }, 0.5);
      };
      // the recorder: wraps the WebAudio calls for the length of one build
      const undo = [];
      const wrap = (proto, name, fmt) => {
        const d = Object.getOwnPropertyDescriptor(proto, name); if (!d) return;
        undo.push(() => Object.defineProperty(proto, name, d));
        if (d.set) Object.defineProperty(proto, name, Object.assign({}, d, { set(v) { if (LOG) LOG.push([name, id(this), fmt(v)]); return d.set.call(this, v); } }));
        else Object.defineProperty(proto, name, Object.assign({}, d, { value: function (...a) { const r = d.value.apply(this, a); if (LOG) LOG.push([name, id(this), a.map(fmt)]); if (r && typeof r === "object" && r !== this && !(r instanceof AudioParam)) id(r); return r; } }));
      };
      let LOG = null, ids = null;
      const id = (o) => { if (!ids.has(o)) { ids.set(o, ids.size); if (LOG) LOG.push(["new", ids.size - 1, o.constructor.name]); } return ids.get(o); };
      const fbits = (x) => { const f = new Float64Array([x]); const u = new Uint32Array(f.buffer); return u[0].toString(16) + "." + u[1].toString(16); };
      const fmt = (v) => (typeof v === "number" ? fbits(v) : v instanceof AudioNode || v instanceof AudioParam ? "#" + id(v)
        : v instanceof AudioBuffer ? "buf" + hash({ numberOfChannels: v.numberOfChannels, getChannelData: (c) => v.getChannelData(c) }) + "x" + v.length
        : v instanceof Float32Array ? "f32:" + hash({ numberOfChannels: 1, getChannelData: () => v }) : typeof v === "string" || typeof v === "boolean" || v == null ? String(v) : "?");
      const NODE_PROTOS = [AudioNode.prototype, AudioScheduledSourceNode.prototype, AudioBufferSourceNode.prototype, OscillatorNode.prototype, BiquadFilterNode.prototype,
        WaveShaperNode.prototype, ConvolverNode.prototype, PannerNode.prototype, DynamicsCompressorNode.prototype, AnalyserNode.prototype, GainNode.prototype, BaseAudioContext.prototype];
      for (const proto of NODE_PROTOS) for (const name of Object.getOwnPropertyNames(proto)) {
        if (name === "constructor" || /^(get|on)/.test(name)) continue;
        const d = Object.getOwnPropertyDescriptor(proto, name);
        if (typeof d.value === "function" || d.set) wrap(proto, name, fmt);
      }
      for (const name of ["value", "setValueAtTime", "linearRampToValueAtTime", "exponentialRampToValueAtTime", "setTargetAtTime", "setValueCurveAtTime", "cancelScheduledValues", "cancelAndHoldAtTime"])
        wrap(AudioParam.prototype, name, fmt);
      const strHash = (str) => { let h = 0x811C9DC5; for (let i = 0; i < str.length; i++) h = Math.imul(h ^ str.charCodeAt(i), 0x01000193) >>> 0; return h; };
      const build = async (ch, opts) => {
        LOG = []; ids = new Map();
        const r = await render(1.6, ch, (E) => scene(E), Object.assign({ mix: mix() }, opts));
        const log = LOG; LOG = null;
        return { log, digest: strHash(JSON.stringify(log)), events: log.length, buf: r.buf };
      };
      let a, b, c, d, e;
      try {
        a = await build(2, { output: "headphones", seed: 1234 });
        b = await build(2, { output: "headphones", seed: 1234 });
        c = await build(2, { output: "headphones", seed: 4321 });
        d = await build(6, { output: "5.1", seed: 1234 });
        e = await build(6, { output: "5.1", seed: 1234 });
      } finally { for (const u of undo.reverse()) u(); LOG = null; }
      const same = (x, y) => x.log.length === y.log.length && JSON.stringify(x.log) === JSON.stringify(y.log);
      const drift = (x, y) => { let m = 0, pk = 0; for (let ch = 0; ch < x.numberOfChannels; ch++) { const p = x.getChannelData(ch), q = y.getChannelData(ch); for (let i = 0; i < p.length; i++) { const v = Math.abs(p[i] - q[i]); if (v > m) m = v; if (Math.abs(p[i]) > pk) pk = Math.abs(p[i]); } } return { maxDiff: m, peak: pk }; };
      const count = (x, k) => x.log.filter((l) => l[0] === k).length;
      out.repeat = { abSame: same(a, b), deSame: same(d, e), acSame: same(a, c), events: a.events, nodes: count(a, "new"), connects: count(a, "connect"),
                     buffers: a.log.filter((l) => l[0] === "buffer").length, digestA: a.digest, digestD: d.digest,
                     abDrift: drift(a.buf, b.buf), deDrift: drift(d.buf, e.buf), acDrift: drift(a.buf, c.buf), rms: rmsAll(a.buf, 0, 1.6),
                     firstDiff: same(a, b) ? null : (() => { for (let i = 0; i < Math.min(a.log.length, b.log.length); i++) if (JSON.stringify(a.log[i]) !== JSON.stringify(b.log[i])) return [i, a.log[i], b.log[i]]; return "length"; })() };
    }
    return out;
  });
  {
    const g = MXR.graph;
    const want = ["music", "ambient", "sfx", "weapons", "voice", "ui", "reverb", "lfe"];
    if (!want.every((b) => g.buses.indexOf(b) >= 0) || !g.strips || !g.lfe || !g.master || g.loud !== 5 || !g.prog) fail(`mixer graph: ${JSON.stringify(g)}`);
    else if (g.kinds.gun !== "weapons" || g.kinds.casing !== "weapons" || g.kinds.snap !== "weapons" || g.kinds.radio !== "voice" || g.kinds.collapse !== "sfx") fail(`sound kinds on the wrong bus: ${JSON.stringify(g.kinds)}`);
    else ok(`mixer graph: ${g.buses.join(" / ")} strips (EQ, compressor, pan, fader, mute, meter) -> master -> limiter -> ceiling clip; gunfire/brass/cracks on weapons, radio on voice; ${g.loud} K-weighted loudness taps in 5.1 after the limiter and ${g.loud} on the program before the master fader (the rider's)`);
    const bad = MXR.routing.filter((r) => !(r.soloRms > 1e-3) || r.mutedNonZero !== 0 || r.otherSoloNonZero !== 0);
    if (bad.length) fail(`routing / mute / solo: ${JSON.stringify(bad)}`);
    else ok(`routing: ${MXR.routing.map((r) => `${r.bus} ${X_db(r.soloRms)} dB solo`).join(", ")}; each is digital silence (0 non-zero samples in 6 channels) when its bus is muted or another bus is soloed`);
    if (!(MXR.soloSafe.withReturn > 1e-4) || !(MXR.soloSafe.returnMuted < MXR.soloSafe.withReturn * 0.01) || MXR.weaponsOff !== 0)
      fail(`solo-safe reverb / fader OFF: ${JSON.stringify(MXR.soloSafe)}, weapons OFF leaves ${MXR.weaponsOff} samples`);
    else ok(`solo: a soloed weapons bus keeps its reverb tail (${X_db(MXR.soloSafe.withReturn)} dB at 0.75-1.15 s, ${X_db(MXR.soloSafe.withReturn) - X_db(MXR.soloSafe.returnMuted)} dB more than with the return muted); weapons fader at OFF = silence`);
    const m = MXR.musicOff;
    if (!(m.onRms > 1e-3) || m.faderNonZero !== 0 || m.presetNonZero !== 0 || !(m.events > 0) || m.meter > -150) fail(`music OFF: ${JSON.stringify(m)}`);
    else ok(`music OFF: music at ${X_db(m.onRms)} dB with the fader up; fader at OFF or the "Music off" preset = 0 non-zero samples (5.1 included), meter ${m.meter.toFixed(0)} dB, the beat keeps its place (${m.events} events)`);
    const lb = MXR.limiter.filter((r) => r.over || !(r.peakDb > -3) || !(r.preMaxDb <= -0.5) || !(r.limiterDb < -1) || (r.lfePreDb !== null && !(r.lfePreDb <= -0.5)) || !(r.kneeFrac < 1e-3));
    if (lb.length) fail(`limiter: ${JSON.stringify(MXR.limiter)}`);
    else ok(`limiter: 30 carbine shots with master / weapons / LFE / reverb at +6 dB, ceiling -1.0 dBFS - limiters alone (clipper bypassed) peak at ${MXR.limiter.map((r) => `${r.output} ${r.preMaxDb.toFixed(2)}${r.lfePreDb !== null ? ` (LFE ${r.lfePreDb.toFixed(2)})` : ""}`).join(", ")} dBFS, ${Math.max(...MXR.limiter.map((r) => r.kneeFrac * 100)).toFixed(3)} % of samples in the clipper's knee at most; with the clipper ${MXR.limiter.map((r) => `${r.peakDb.toFixed(2)} (limiter ${r.limiterDb.toFixed(1)} dB)`).join(", ")}`);
    const mt = MXR.meters.filter((r) => Math.abs(r.master - 20 * Math.log10(0.5)) > 0.15 || Math.abs(r.weapons - r.expectWeapons) > 0.15 || Math.abs(r.weaponsRms - (r.expectWeapons - 3.01)) > 0.2);
    if (mt.length) fail(`meters: ${JSON.stringify(MXR.meters)}`);
    else ok(`meters: per channel - a 0.5 sine hard right on the master reads ${MXR.meters.map((r) => r.master.toFixed(2)).join(" / ")} dBFS and one on the weapons bus's last channel ${MXR.meters.map((r) => r.weapons.toFixed(2)).join(" / ")} dBFS (expected ${MXR.meters[0].expectWeapons.toFixed(2)}) in stereo / 5.1 / 7.1`);
    const c = MXR.crack;
    const rOn = c.rifle, pc = c.predicted, lat = R.latencyMs / 1000;
    const crackOk = rOn.length >= 2 && Math.abs(rOn[0] - lat - pc.crack) < 0.003 && Math.abs(rOn[1] - lat - pc.blast) < 0.003 && c.rifleCue && !c.supCue && !c.behind;
    const supOk = c.sup.length >= 1 && Math.abs(c.sup[0] - lat - pc.blast) < 0.003 && c.supPre === 0;
    if (!crackOk || !supOk) fail(`supersonic crack: ${JSON.stringify(c)} (latency ${R.latencyMs} ms)`);
    else ok(`crack: 80 m downrange, 2 m off the line, the 5.56 crack lands ${((rOn[0] - lat) * 1000).toFixed(1)} ms (Mach cone: ${(pc.crack * 1000).toFixed(1)}), the blast ${((rOn[1] - lat) * 1000).toFixed(1)} ms (r/c: ${(pc.blast * 1000).toFixed(1)}); suppressed subsonic 9 mm: silence until its blast; no crack behind the muzzle`);
    const sb = MXR.side.filter((s) => (s.want === "right" ? !(s.db > 6) : !(s.db < -6)));
    if (sb.length) fail(`listener orientation: ${JSON.stringify(sb)}`);
    else ok(`3D orientation: right of camera is louder right in HRTF / equal-power / 5.1 at yaw 0 and pi/2 (${MXR.side.filter((s) => s.want === "right").map((s) => "+" + s.db.toFixed(0)).join(" ")} dB), left mirrors (${MXR.side.filter((s) => s.want === "left").map((s) => s.db.toFixed(0)).join(" ")} dB)`);
    const h = MXR.height;
    if (!(h.topOverhead > 2 * h.earOverhead) || !(h.topEar < 1e-6) || !(h.fold51 > 1e-3)) fail(`height layer: ${JSON.stringify(h)}`);
    else ok(`height: 7.1.4 renders an overhead object ${X_db(h.topOverhead) - X_db(h.earOverhead)} dB into the top layer and an ear-level one not at all; 5.1 folds the overhead object into the ear ring ("${h.notes[1]}")`);
    const d = MXR.distance;
    const dk = d.nearTilt - d.farTilt;
    if (Math.abs(d.nearT - Math.hypot(5, 0.1) / 343) > 0.001 || Math.abs(d.farT - Math.hypot(120, 0.1) / 343) > 0.001 || !(dk > 5) || Math.abs(dk - d.isoDb) > 3) fail(`distance cues: ${JSON.stringify(d)}`);
    else ok(`distance: arrival ${(d.nearT * 1000).toFixed(1)} ms at 5 m, ${(d.farT * 1000).toFixed(1)} ms at 120 m; 8 kHz vs 500 Hz ${dk.toFixed(1)} dB darker at 120 m than at 5 m (ISO 9613-1 at 20 C / 70 % RH: ${d.isoDb.toFixed(1)} dB)`);
    const airBad = MXR.air.filter((r) => (r.f <= 8000 || r.d <= 120) && r.iso < 30 && Math.abs(r.chain - r.iso) > Math.max(1.2, 0.12 * r.iso));
    if (airBad.length) fail(`air absorption chain vs ISO 9613-1: ${JSON.stringify(airBad)}`);
    else ok(`air: the chain's measured response follows ISO 9613-1 band by band - ${[30, 120, 400].map((d) => `${d} m: ` + MXR.air.filter((r) => r.d === d && [2000, 4000, 6000, 8000].indexOf(r.f) >= 0).map((r) => `${r.f / 1000}k ${r.chain.toFixed(1)}/${r.iso.toFixed(1)}`).join(" ")).join("; ")} dB (chain / table; worst ${Math.max(...MXR.air.filter((r) => r.iso < 30 && (r.f <= 8000 || r.d <= 120)).map((r) => Math.abs(r.chain - r.iso))).toFixed(2)} dB where the loss is under 30 dB)`);
    const xo = MXR.lfeXo;
    if (!(xo.peakDb <= 0.05) || Math.abs(xo.at80 + 6.06) > 0.3 || Math.abs(xo.at25 + 3.01) > 0.2 || !(xo.at160 < -20)) fail(`LFE band filters resonate or miss their corners: ${JSON.stringify(xo)}`);
    else ok(`LFE band: 25 Hz high-pass ${xo.at25.toFixed(2)} dB at 25 Hz (Butterworth -3.01), LR4 ${xo.at80.toFixed(2)} dB at 80 Hz (-6.02 plus the high-pass), ${xo.at160.toFixed(1)} dB at 160 Hz, never above ${xo.peakDb.toFixed(2)} dB from 15 Hz to 1 kHz (no resonant peak)`);
    if (!(MXR.slap.echoDb > 6)) fail(`slapback: ${JSON.stringify(MXR.slap)}`);
    else ok(`slapback: a facade 30 m behind the shooter returns the blast ${MXR.slap.predictedMs.toFixed(0)} ms after the direct sound, ${MXR.slap.echoDb.toFixed(0)} dB over the gap before it`);
    const b = MXR.brass;
    if (!(b.steel.bounces > b.concrete.bounces && b.concrete.bounces > b.drywall.bounces) || !(b.steel.plate > 4 * b.concrete.plate) || !(b.hullHz < 2500))
      fail(`brass by material: ${JSON.stringify(b)}`);
    else ok(`brass: ${b.steel.bounces} bounces on steel (and the plate rings at 640 Hz), ${b.concrete.bounces} on concrete, ${b.drywall.bounces} on drywall; a 12 ga hull clacks at ${b.hullHz} Hz`);
    const am = MXR.automix;
    if (!(am.auto.during - am.auto.before < -3) || !(am.auto.duckDb < -3) || !(am.auto.eqDb < -0.3) || !am.auto.auto || Math.abs(am.manual.during - am.manual.before) > 0.5 || am.manual.duckDb !== 0)
      fail(`automix: ${JSON.stringify(am)}`);
    else ok(`automix: a gunshot ducks AUTO music ${(am.auto.during - am.auto.before).toFixed(1)} dB (readout ${am.auto.duckDb.toFixed(1)} dB, low-mid carve ${am.auto.eqDb.toFixed(1)} dB); a MANUAL music bus moves ${(am.manual.during - am.manual.before).toFixed(2)} dB`);
    if (am.quiet.some((q) => q.duckDb !== 0 || q.eqDb !== 0)) fail(`automix ducks on sounds she cannot hear: ${JSON.stringify(am.quiet)}`);
    else ok("automix: a shot at gain 0, a guard's carbine 100 m away (-41 dB) and a landing casing duck and carve nothing");
    const extra = am.cost.auto.calls - am.cost.flat.calls;
    if (!(extra <= 40)) fail(`automix cost: ${extra.toFixed(1)} automation calls per weapons voice (${JSON.stringify(am.cost)})`);
    else ok(`automix cost: ${extra.toFixed(1)} AudioParam automation calls per weapons voice on top of the voice itself (150 minigun shots at 3000 rpm), ${am.cost.auto.ms.toFixed(2)} ms of JS per shot with automix vs ${am.cost.flat.ms.toFixed(2)} ms flat`);
    const rd = MXR.rider, rExp = -24 - rd.a.prog;
    if (!(rd.a.autoGainDb > 1.5) || Math.abs(rd.a.autoGainDb - rd.b.autoGainDb) > 0.05 || Math.abs(rd.a.prog - rd.b.prog) > 0.05 || !(rd.a.autoGainDb < rExp + 0.05))
      fail(`loudness rider on the engine: ${JSON.stringify(rd)}`);
    else ok(`rider on a real engine: program ${rd.a.prog.toFixed(2)} LUFS measured before the master fader; after 10 s the master is +${rd.a.autoGainDb.toFixed(2)} dB on its way to +${rExp.toFixed(2)}, the same (+${rd.b.autoGainDb.toFixed(2)}) with the master fader at -6 dB; output short-term ${rd.a.out.toFixed(1)} / ${rd.b.out.toFixed(1)} LUFS`);
    const lu = MXR.loudness;
    if (Math.abs(lu.integrated + 20) > 0.2 || !(lu.seconds > 5)) fail(`loudness meter: ${JSON.stringify(lu)}`);
    else ok(`loudness: a -20 dBFS 997 Hz sine in L+R measures ${lu.integrated.toFixed(2)} LUFS integrated (BS.1770 K-weighting, 400 ms blocks, -70 / -10 LU gates; ${lu.seconds.toFixed(1)} s with 2 s of silence gated out)`);
    const rp = MXR.repeat;
    const rel = (x) => x.maxDiff / Math.max(1e-9, x.peak);
    if (!rp.abSame || !rp.deSame || rp.acSame || !(rp.rms > 1e-3) || !(rel(rp.abDrift) < 1e-3) || !(rel(rp.deDrift) < 1e-3) || !(rel(rp.acDrift) > 1e-2))
      fail(`offline renders not repeatable: ${JSON.stringify(rp)}`);
    else ok(`repeatable: a 1.6 s scene (SMG burst with images and cracks, shotgun, brass on steel, radio, drill, rain) builds the identical graph twice with seed 1234 in HRTF and 5.1 (${rp.nodes} nodes, ${rp.connects} connections, ${rp.buffers} buffers, ${rp.events} logged calls, digest ${rp.digestA.toString(16)} / ${rp.digestD.toString(16)}); seed 4321 differs; the two renders agree to ${(20 * Math.log10(Math.max(1e-12, rel(rp.abDrift)))).toFixed(0)} / ${(20 * Math.log10(Math.max(1e-12, rel(rp.deDrift)))).toFixed(0)} dB of peak (the browser adds several connections into one input in memory-address order, so the last bits of a sum can differ and the compressors carry that a little further)`);
  }

  // ---- 4. live: a real AudioContext ----
  const L = await page.evaluate(async () => {
    const st = window.__studio;
    st.setLiveMode(true);
    st.liveReset();
    st.bootGate.cut("test");                            // the world starts at the cut
    const started = st.audio.enable();
    const E = st.audio.engine();
    if (!E) return { started, error: st.audio.state.error };
    if (E.ctx.state !== "running") { try { await E.ctx.resume(); } catch (e) { /* headless */ } }
    const v0 = E.voices;
    st.teleport(-20, 0, 0); st.aim(Math.PI / 2, 0);
    st.setWeapon("right", "12ga-breacher");
    st.fire("r");
    const v1 = E.voices;
    st.live.heat = 4;
    st.audio.frame(1 / 60);
    const tier = E.drill.tier;
    await new Promise((r) => setTimeout(r, 400));
    st.audio.frame(1 / 60);
    // the spent hull is a physical object: its sound comes when it lands
    st.audio.clearLog();
    st.simulate(1.5);
    const hulls = st.audio.log().filter((c) => c.kind === window.GFAcoustics.SOUND.Casing).map((c) => c.casing);
    // the listener turns with her, with no new sound
    st.aim(Math.PI / 2 + 2.0, 0);
    st.audio.frame(1 / 60);
    const lisYaw = E.listener.yaw, playerYaw = st.live.player.yaw;
    // who fired: a guard's carbine in the same tick as her SMG stays a guard's
    const SOUND = window.GFAcoustics.SOUND, last = () => { const l = st.audio.log(); return l[l.length - 1]; };
    const pick = (c) => ({ weapon: c.weapon, own: !!c.own, dir: !!c.dir });
    st.aim(0, 0);
    st.setWeapon("left", "smg-9");
    st.audio.clearLog();
    st.fire("l");
    const smg = pick(st.audio.log().find((c) => c.kind === SOUND.Gunshot) || {});
    const pp = st.live.player.pos;
    st.audio.sound(SOUND.Gunshot, [pp[0] + 16, pp[1] + 1.4, pp[2]]);
    const guardSameTick = pick(last());
    // ... and one 9 m from her tank, while her own cannon shot is hers
    const tank = { type: 2, spec: st.vehicles.specs[2], pos: [pp[0], pp[1], pp[2]], yaw: 0, vel: 0, vy: 0, aim: 0, hp: 2400, destroyed: false, ammo: 5, cooldown: 0 };
    st.live.mount = tank;
    st.aim(0, 0.6);                                     // the round goes up into the sky
    st.audio.sound(SOUND.Gunshot, [pp[0] + 9, pp[1] + 1.4, pp[2]]);
    const guardNearTank = pick(last());
    st.audio.clearLog();
    st.fire("r");
    const cannon = pick(st.audio.log().find((c) => c.kind === SOUND.Gunshot || c.kind === SOUND.Launcher) || {});
    st.live.mount = null;
    st.aim(Math.PI / 2, 0);
    const muted = !st.audio.toggle();
    const after = E.muted;
    st.audio.toggle();
    return { started, state: E.ctx.state, voices: E.voices - v0, played: Object.assign({}, E.played), tier, drillOn: E.drill.on,
             bars: E.drill.nextBar, muted, after, surround: E.surround, ambient: E.ambientOn, hulls, lisYaw, playerYaw,
             smg, guardSameTick, guardNearTank, cannon };
  });
  if (!L.started) fail(`live: the sound button could not start WebAudio (${L.error})`);
  else if (!(L.voices >= 2) || !L.played[3] || !L.played[11]) fail(`live: firing the 12 ga played ${L.voices} voices ${JSON.stringify(L.played)}`);
  else if (L.tier !== 4 || !L.drillOn || !(L.bars >= 1)) fail(`live: drill tier ${L.tier}, on ${L.drillOn}, ${L.bars} bars scheduled`);
  else if (!L.muted || !L.after) fail("live: the sound toggle does not mute");
  else ok(`live: AudioContext ${L.state}, 12 ga fire played ${L.voices} voices (the shot, then the hull when it lands), drill follows heat 4 (${L.bars} bars scheduled), rain bed on, mute works`);
  if (!L.hulls || !L.hulls.length || L.hulls.some((h) => h !== "hull12")) fail(`live brass: the 12 ga's spent cases landed as ${JSON.stringify(L.hulls)}`);
  else ok(`live brass: the 12 ga's spent case lands as a hull (${L.hulls.join(", ")}), not rifle brass`);
  if (!(Math.abs(L.lisYaw - L.playerYaw) < 1e-9)) fail(`live listener: engine yaw ${L.lisYaw} while the player faces ${L.playerYaw}`);
  else ok(`live listener: after a 2 rad turn and one audio frame (no new sound) the engine's listener yaw is ${L.lisYaw.toFixed(4)} = the player's`);
  const own = (x, w) => x.weapon === w && x.own && x.dir, guard = (x) => x.weapon === "carbine-556" && !x.own && !x.dir;
  if (!own(L.smg, "smg-9") || !guard(L.guardSameTick) || !guard(L.guardNearTank) || !own(L.cannon, "cannon-120"))
    fail(`live shot attribution: ${JSON.stringify({ smg: L.smg, guardSameTick: L.guardSameTick, guardNearTank: L.guardNearTank, cannon: L.cannon })}`);
  else ok("live shots: her SMG and her tank's 120 mm are hers (profile, aim, own); a guard's shot in the same tick as the SMG, or 9 m from the tank, stays a guard's carbine");

  // ---- a key held when the mixer opens is still released ----
  {
    await page.evaluate(() => { const st = window.__studio; st.setLiveMode(true); st.bootGate.cut("test"); st.live.input.keys.w = false;
      if (document.activeElement && document.activeElement.blur) document.activeElement.blur(); });
    await page.keyboard.down("w");
    const held = await page.evaluate(() => window.__studio.live.input.keys.w === true);
    const inPanel = await page.evaluate(() => { document.getElementById("mixerBtn").click(); const P = document.getElementById("mixer"); return !!P && P.contains(document.activeElement); });
    await page.keyboard.up("w");
    const K = await page.evaluate(() => { const r = window.__studio.live.input.keys.w; window.__studio.audio.state.mixer.hide(); return r; });
    if (!held || !inPanel || K !== false) fail(`stuck key: held ${held}, focus in the panel ${inPanel}, w after release ${K}`);
    else ok("keys: W held in live play, the mixer opened (focus in the panel), W released - the game sees the release (no stuck key)");
  }

  // ---- 6. the options panel, persistence, and a page whose storage throws ----
  const U = await page.evaluate(async () => {
    const st = window.__studio, M = st.audio.state.mixer, MX = window.GFMixer;
    if (!M) return { error: "no mixer controller" };
    const out = {};
    try { window.localStorage.removeItem(MX.KEY); } catch (e) { /* none */ }
    st.bootGate.cut("test");
    M.preset("Default");
    const btn = document.getElementById("mixerBtn");
    out.btnInTop = !!(btn && btn.closest && btn.closest("#top"));
    btn.click();
    const P = document.getElementById("mixer");
    out.open = !!P && getComputedStyle(P).display !== "none";
    out.strips = P ? P.querySelectorAll(".gfmix-strip").length : 0;
    out.sliders = P ? P.querySelectorAll('[role="slider"]').length : 0;
    out.expanded = btn.getAttribute("aria-expanded");
    // keyboard: End takes the music fader to OFF; keys typed here never reach the game
    const mf = P.querySelector('.gfmix-strip[data-bus="music"] .gfmix-fader');
    mf.focus();
    mf.dispatchEvent(new KeyboardEvent("keydown", { key: "End", bubbles: true }));
    out.musicDb = M.settings.buses.music.faderDb;
    st.live.input.keys.w = false;
    mf.dispatchEvent(new KeyboardEvent("keydown", { key: "w", bubbles: true }));
    out.keyLeak = st.live.input.keys.w === true;
    // a mouse drag over the panel does not turn the player (live mode reads
    // mousemove with a button held at the document)
    st.setLiveMode(true);
    out.liveOn = !!st.live.on;
    st.live.input.dx = 0;
    mf.dispatchEvent(new MouseEvent("mousemove", { clientX: 10, clientY: 10, movementX: 40, movementY: 5, buttons: 1, bubbles: true }));
    out.camLeak = st.live.input.dx !== 0;
    // touch / mouse: a pointer drag to the top of the weapons fader is +6 dB
    const wf = P.querySelector('.gfmix-strip[data-bus="weapons"] .gfmix-fader');
    const rc = wf.getBoundingClientRect();
    const pe = (type, y) => new PointerEvent(type, { clientX: rc.left + rc.width / 2, clientY: y, pointerId: 7, pointerType: "touch", bubbles: true });
    wf.dispatchEvent(pe("pointerdown", rc.bottom - 20)); wf.dispatchEvent(pe("pointermove", rc.top - 10)); wf.dispatchEvent(pe("pointerup", rc.top - 10));
    out.weaponsDb = M.settings.buses.weapons.faderDb;
    // AUTO -> MANUAL on music, and an EQ edit on an AUTO bus takes it over
    P.querySelector('.gfmix-strip[data-bus="music"] .gfmix-mode').click();
    out.musicMode = M.settings.buses.music.mode;
    out.musicAuto = M.resolved().strips.music.auto;
    P.querySelector('.gfmix-strip[data-bus="voice"] .gfmix-name').click();
    out.voiceBefore = M.settings.buses.voice.mode;
    const low = P.querySelector('.gfmix-insp input[aria-label="low dB"]');
    low.value = "-9"; low.dispatchEvent(new Event("input", { bubbles: true })); low.dispatchEvent(new Event("change", { bubbles: true }));
    out.voiceAfter = M.settings.buses.voice.mode; out.voiceLow = M.settings.buses.voice.eq.lowDb;
    // the engine follows, the meters run
    await new Promise((r) => setTimeout(r, 300));
    const E = st.audio.engine();
    out.engMusic = E ? E.bus.music.fader.gain.value : null;
    out.engWeapons = E ? E.bus.weapons.fader.gain.value : null;
    out.engVoiceLow = E ? E.bus.voice.eqLow.gain.value : null;
    M.tick(1 / 60);
    const s = M.status();
    out.statusBuses = s && s.mix ? Object.keys(s.mix.buses).length : 0;
    // a solo shows on the button; it is never stored
    P.querySelector('.gfmix-strip[data-bus="ui"] .gfmix-s').click();
    out.soloBtn = btn.textContent;
    let rawSolo = null;
    try { rawSolo = window.localStorage.getItem(MX.KEY); } catch (e) { rawSolo = null; }
    out.soloStored = !!rawSolo && /"solo":true/.test(rawSolo);
    P.querySelector('.gfmix-strip[data-bus="ui"] .gfmix-s').click();
    out.soloBtnAfter = btn.textContent;
    out.readout = P.querySelector(".gfmix-loud").textContent;
    let raw = null;
    try { raw = window.localStorage.getItem(MX.KEY); } catch (e) { raw = null; }
    out.storedOff = !!raw && MX.fromJSON(raw).buses.music.faderDb === -Infinity;
    P.dispatchEvent(new KeyboardEvent("keydown", { key: "Escape", bubbles: true }));
    out.closed = getComputedStyle(P).display === "none";
    return out;
  });
  // the same settings come back when the studio is opened again (a new page in
  // the same browser profile; the first one is closed)
  const page2 = await mainCtx.newPage();
  page2.on("pageerror", (e) => errors.push(e.message));
  await page.close();
  await page2.goto("file://" + target, { waitUntil: "load", timeout: 120000 });
  await page2.waitForFunction("window.__studioReady === true", { timeout: 60000 });
  const U2 = await page2.evaluate(() => {
    const M = window.__studio.audio.state.mixer;
    const r = { musicDb: M.settings.buses.music.faderDb, weaponsDb: M.settings.buses.weapons.faderDb, voiceMode: M.settings.buses.voice.mode };
    M.preset("Default");
    try { window.localStorage.removeItem(window.GFMixer.KEY); } catch (e) { /* none */ }
    return r;
  });
  if (U.error) fail(`mixer panel: ${U.error}`);
  else if (!U.btnInTop || !U.open || U.strips !== 9 || U.sliders !== 9 || U.expanded !== "true" || !U.closed) fail(`mixer panel: ${JSON.stringify(U)}`);
  else if (U.musicDb !== -Infinity || U.keyLeak || !U.liveOn || U.camLeak || !(U.weaponsDb > 5.9) || U.engMusic !== 0 || !(Math.abs(U.engWeapons - 1.995) < 0.01)) fail(`mixer controls: ${JSON.stringify(U)}`);
  else if (U.musicMode !== "manual" || U.musicAuto || U.voiceBefore !== "auto" || U.voiceAfter !== "manual" || U.voiceLow !== -9 || U.engVoiceLow !== -9) fail(`AUTO / MANUAL: ${JSON.stringify(U)}`);
  else if (U.statusBuses !== 8 || !U.storedOff || U2.musicDb !== -Infinity || !(U2.weaponsDb > 5.9) || U2.voiceMode !== "manual") fail(`mixer persistence: ${JSON.stringify(U)} / ${JSON.stringify(U2)}`);
  else if (U.soloBtn !== "mixer · solo" || U.soloStored || U.soloBtnAfter !== "mixer") fail(`solo warning / storage: ${JSON.stringify(U)}`);
  else ok(`options: the "mixer" button in the top bar opens 9 strips (8 buses + master); End on a focused fader = music OFF (engine gain ${U.engMusic}), a touch drag = weapons +6 dB, keys and mouse drags stay out of the game, AUTO->MANUAL and an EQ edit takes a bus over; a solo shows on the button ("${U.soloBtn}") and is not stored; Escape closes; opening the studio again restores it from localStorage`);
  {
    const ctx2 = await browser.newContext({ viewport: { width: 900, height: 640 } });
    await ctx2.addInitScript(() => {
      const boom = () => { throw new DOMException("storage blocked", "SecurityError"); };
      Object.defineProperty(window, "localStorage", { configurable: true, get: boom });
      Object.defineProperty(window, "sessionStorage", { configurable: true, get: boom });
    });
    const p2 = await ctx2.newPage();
    const errs2 = [];
    p2.on("pageerror", (e) => errs2.push(e.message));
    await p2.goto("file://" + target, { waitUntil: "load", timeout: 120000 });
    await p2.waitForFunction("window.__studioReady === true", { timeout: 60000 });
    const B = await p2.evaluate(async () => {
      const st = window.__studio;
      st.bootGate.cut("test");
      const M = st.audio.state.mixer;
      const out = { hasMixer: !!M, preset: M && M.settings.preset, blocked: (() => { try { void window.localStorage; return false; } catch (e) { return true; } })() };
      document.getElementById("mixerBtn").click();
      const P = document.getElementById("mixer");
      out.open = !!P && getComputedStyle(P).display !== "none";
      P.querySelector('.gfmix-strip[data-bus="music"] .gfmix-m').click();
      P.querySelector(".gfmix-preset").click();
      out.saveFails = M.saveFails;
      const E = st.audio.engine();
      if (E && E.ctx.state !== "running") { try { await E.ctx.resume(); } catch (e) { /* headless */ } }
      const v0 = E ? E.voices : 0;
      st.setLiveMode(true); st.teleport(-20, 0, 0); st.aim(Math.PI / 2, 0); st.setWeapon("right", "12ga-breacher"); st.fire("r");
      st.simulate(1.5);
      out.voices = E ? E.voices - v0 : -1;
      out.gun = E ? !!E.played[3] && !!E.played[11] : false;
      out.engine = !!E;
      return out;
    });
    await ctx2.close();
    if (errs2.length || !B.blocked || !B.hasMixer || B.preset !== "Default" || !B.open || !(B.saveFails >= 2) || !B.engine || !(B.voices >= 2) || !B.gun)
      fail(`blocked storage: ${JSON.stringify(B)} errors ${errs2.slice(0, 2).join(" | ")}`);
    else ok(`blocked storage: with localStorage throwing, the studio boots on the default mix, the panel opens and edits apply (${B.saveFails} saves refused quietly), live fire still plays (the 12 ga and its hull: ${B.voices} voices), 0 page errors`);
  }

  if (errors.length) fail("page errors: " + errors.slice(0, 3).join(" | "));
  await browser.close();
  if (failures === 0) console.log("PASS audio: C++/JS acoustics parity, 5.1 DSP graph, measured gunfire/sub/occlusion/reverb/snap/brass/radio/rotor/heartbeat, -24 dB hitstop, drill beat, live engine, mixer (routing/mute/solo/OFF/limiter/automix/loudness), 3D orientation + height, crack geometry, repeatable renders, options panel + storage");
  process.exit(failures === 0 ? 0 : 1);
})().catch((e) => { console.log("FAIL audio: " + (e && e.stack || e)); process.exit(1); });
