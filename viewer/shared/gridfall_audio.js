/* ===========================================================================
   viewer/shared/gridfall_audio.js - acoustics + procedural audio (WS-6, mixer)

   Injected by scripts/pack_viewer.py into the GridEd Studio (followed by
   viewer/shared/gridfall_mixer.js, the mixer model / automix / options UI).

   GFAcoustics  A JavaScript port of src/audio/acoustics.hpp: the same tables,
                the same occluder rule (every active solid box on the segment,
                combined in box-id order), the same six-ray Sabine RT60 probe,
                the same portal diffraction and the same -24 dB / 120 ms
                hitstop. tools/ci/check_audio.js (gate 25) runs it over the
                boxes in content/golden/acoustics.json, which the C++ runtime
                writes with --audiotest, and requires the results to agree.
                Live play uses it to hear the JS sandbox; replay plays the
                cues the C++ simulation evaluated itself (trace field "au").

   GFAudio      A WebAudio engine with no sample files at all. Every sound is
                synthesised and everything random is seeded (mulberry32), so an
                OfflineAudioContext render of the same calls builds the same
                graph, bit for bit, every time. (The rendered samples agree
                to about -80 dB of peak, not bit for bit: the browser sums
                three or more connections into one input in an order it does
                not keep.)

                Mixer: channel strips for music, ambient, sfx, weapons, voice,
                ui, the reverb return and the LFE into a master with a
                two-stage limiter (the LFE has its own in 5.1 and up) and a
                hard ceiling. Each strip: 3-band EQ, compressor, pan, fader
                with a true OFF, mute / solo gains, a reverb send, per-channel
                peak + RMS meters, and lanes the automatic mix drives
                (ducking, a low-mid carve, a harshness tamer). The sends and
                the LFE of a strip's voices follow its level and mute.

                Object-based 3D audio: every positional sound is an object at
                a world position rendered for the output mode - HRTF binaural
                for headphones, equal-power stereo, or vector-base amplitude
                panning over 5.1 / 7.1 / 7.1.4 speakers (height layer only
                with 12 output channels; otherwise heights fold into the ear
                ring). Distance gain and occlusion come from GFAcoustics, air
                absorption from ISO 9613-1, propagation delay at 343 m/s.

                Gunfire: per-weapon profiles - a Friedlander muzzle-blast
                pulse, the turbulent jet and bore boom, the mechanical action
                on its own timeline, the supersonic crack placed by Mach-cone
                geometry with Whitham's N-wave, suppressors, ground and wall
                image sources (slapback), indoor rooms vs outdoor echoes, and
                brass that rings differently on glass, drywall, concrete and
                steel. Plus supersonic snaps, radio static, rotor blades,
                blasts, collapses, the execution slam, the Venom heartbeat,
                rain, and an optional dark Toronto-drill beat whose layers
                follow the heat tier.
   =========================================================================== */
(function (root) {
  "use strict";

  // ===========================================================================
  // 1. GFAcoustics - port of src/audio/acoustics.hpp
  // ===========================================================================
  const SOUND = { None: 0, Gunshot: 1, Suppressed: 2, Shotgun: 3, Launcher: 4, Explosion: 5, Collapse: 6,
                  Execution: 7, Takedown: 8, Heartbeat: 9, Snap: 10, Casing: 11, Radio: 12, Rotor: 13,
                  Flashbang: 14 };
  const SOUND_NAMES = Object.keys(SOUND);
  // [level, lfe, lfe_hz, ducks, delay_sub] - kSounds
  const SOUNDS = [
    [0.00, 0.00, 0, 0, 0], [0.85, 0.80, 50, 0, 0], [0.22, 0.10, 58, 0, 0], [1.00, 0.90, 46, 0, 0],
    [0.55, 0.50, 44, 0, 0], [1.00, 1.00, 42, 0, 0], [0.95, 1.00, 45, 1, 0], [0.70, 0.75, 48, 1, 0],
    [0.08, 0.00, 0, 0, 0], [0.60, 0.90, 55, 0, 0], [0.50, 0.00, 0, 0, 0], [0.10, 0.00, 0, 0, 21000],
    [0.30, 0.00, 0, 0, 0], [0.90, 0.35, 40, 0, 0], [1.00, 0.60, 52, 0, 0],
  ];
  // [loss_db, trans, trans_lf, cutoff_hz, absorption] - kMaterials (Glass, Drywall, Concrete, Steel, Bedrock)
  const MATERIALS = [
    [8, 0.398107171, 0.794328235, 5000, 0.10], [12, 0.251188643, 0.707945784, 2000, 0.12],
    [30, 0.031622777, 0.421696503, 500, 0.10], [26, 0.050118723, 0.473151259, 700, 0.08],
    [50, 0.003162278, 0.237137371, 150, 0.08],
  ];
  const K = {
    clearHz: 20000, ref: 1, lfeRef: 2, multiWall: 0.7, diffraction: 0.707945784, portalReach: 30,
    probeOpen: 6, probeMax: 40, air: 0.003, minRt: 0.15, maxRt: 6,
    duckDb: -24, duckGain: 0.063095734, duckHoldSub: 7200, duckReleaseSub: 3600, subPerSec: 60000,
    speedOfSound: 343,
  };
  const BOX = { solid: 1, destructible: 2, light: 4, portal: 8, cover: 16, structural: 32 };
  const OPENABLE = BOX.destructible | BOX.structural | BOX.portal;

  // boxes: [{min:[x,y,z], max:[x,y,z], mat, flags, active?}] or golden rows
  // [mnx, mny, mnz, mxx, mxy, mxz, mat, flags]; index = box id.
  function makeWorld(boxes) {
    const w = { boxes: [], portals: [] };
    for (let i = 0; i < boxes.length; i++) {
      const b = boxes[i];
      const row = Array.isArray(b);
      const mn = row ? [b[0], b[1], b[2]] : b.min, mx = row ? [b[3], b[4], b[5]] : b.max;
      w.boxes.push({
        mn: [Math.min(mn[0], mx[0]), Math.min(mn[1], mx[1]), Math.min(mn[2], mx[2])],
        mx: [Math.max(mn[0], mx[0]), Math.max(mn[1], mx[1]), Math.max(mn[2], mx[2])],
        mat: row ? b[6] : (b.mat | 0), flags: row ? b[7] : (b.flags | 0),
        active: row ? true : b.active !== false,
      });
    }
    for (let i = 0; i < w.boxes.length; i++) {
      if ((w.boxes[i].flags & OPENABLE) || !w.boxes[i].active) w.portals.push(i);
    }
    return w;
  }
  function setActive(w, id, on) { if (w.boxes[id]) w.boxes[id].active = !!on; }
  function addPortal(w, id) { if (id >= 0 && w.portals.indexOf(id) < 0) w.portals.push(id); }

  const invOf = (d) => 1 / (Math.abs(d) < 1e-9 ? 1e-9 : d);
  // GeometryWorld::ray_box: entry distance along a unit ray, -1 on a miss
  function slab(b, o, inv, tmax) {
    let tmin = 0;
    for (let a = 0; a < 3; a++) {
      let t0 = (b.mn[a] - o[a]) * inv[a], t1 = (b.mx[a] - o[a]) * inv[a];
      if (t0 > t1) { const t = t0; t0 = t1; t1 = t; }
      if (t0 > tmin) tmin = t0;
      if (t1 < tmax) tmax = t1;
      if (tmin > tmax) return -1;
    }
    return tmin;
  }
  const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
  const len3 = (v) => Math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
  const dist3 = (a, b) => len3(sub(a, b));
  const clampf = (v, lo, hi) => (v < lo ? lo : (v > hi ? hi : v));

  function occlusion(w, a, b) {
    const o = { count: 0, trans: 1, transLf: 1, cutoff: K.clearHz };
    const d = sub(b, a);
    const len = len3(d);
    if (len < 1e-4) return o;
    const inv = [invOf(d[0] / len), invOf(d[1] / len), invOf(d[2] / len)];
    for (let i = 0; i < w.boxes.length; i++) {
      const bx = w.boxes[i];
      if (!bx.active || !(bx.flags & BOX.solid)) continue;
      if (slab(bx, a, inv, len) < 0) continue;
      const m = MATERIALS[bx.mat] || MATERIALS[2];
      o.trans *= m[1];
      o.transLf *= m[2];
      o.cutoff = o.count === 0 ? m[3] : Math.min(o.cutoff, m[3]) * K.multiWall;
      o.count++;
    }
    return o;
  }

  // GeometryWorld::raycast (+ raycast_vertical for a straight up/down probe)
  function firstHit(w, o, dir, maxT) {
    let best = maxT, mat = -1;
    if (Math.hypot(dir[0], dir[2]) < 1e-6) {
      const inv = [1e9, 1 / dir[1], 1e9];
      for (const bx of w.boxes) {
        if (!bx.active || !(bx.flags & BOX.solid)) continue;
        if (o[0] < bx.mn[0] || o[0] > bx.mx[0] || o[2] < bx.mn[2] || o[2] > bx.mx[2]) continue;
        const t = slab(bx, o, inv, best);
        if (t >= 0 && t < best) { best = t; mat = bx.mat; }
      }
    } else {
      const l = len3(dir);
      const inv = [invOf(dir[0] / l), invOf(dir[1] / l), invOf(dir[2] / l)];
      for (const bx of w.boxes) {
        if (!bx.active || !(bx.flags & BOX.solid)) continue;
        const t = slab(bx, o, inv, best);
        if (t >= 0 && t < best) { best = t; mat = bx.mat; }
      }
    }
    return mat >= 0 && best <= maxT ? { t: best, mat } : null;
  }

  const PROBE_DIRS = [[1, 0, 0], [-1, 0, 0], [0, 0, 1], [0, 0, -1], [0, 1, 0], [0, -1, 0]];
  function roomRt60(w, p) {
    const dist = [], alpha = [];
    for (const d of PROBE_DIRS) {
      const h = firstHit(w, p, d, K.probeMax);
      if (h) { dist.push(Math.max(0.05, h.t)); alpha.push((MATERIALS[h.mat] || MATERIALS[2])[4]); }
      else { dist.push(K.probeOpen); alpha.push(1); }
    }
    const lx = dist[0] + dist[1], lz = dist[2] + dist[3], ly = dist[4] + dist[5];
    const v = lx * ly * lz;
    const a = ly * lz * (alpha[0] + alpha[1]) + ly * lx * (alpha[2] + alpha[3]) + lx * lz * (alpha[4] + alpha[5]) +
              4 * K.air * v;
    return clampf(a > 1e-6 ? 0.161 * v / a : K.maxRt, K.minRt, K.maxRt);
  }

  // Acoustics::evaluate - what a listener at `lis` hears of `kind` from `src`
  function evaluate(w, src, lis, kind, scale) {
    const sp = SOUNDS[kind] || SOUNDS[0];
    const ls = scale === undefined ? 1 : scale;
    const r = { gain: 0, lowpass: K.clearHz, rt60: K.minRt, lfe: 0, lfeHz: 0, distance: dist3(src, lis),
                path: 0, walls: 0, portal: -1 };
    r.rt60 = roomRt60(w, src);
    r.lfeHz = sp[1] > 0 ? sp[2] : 0;
    const level = sp[0] * ls;
    const distGain = K.ref / Math.max(K.ref, r.distance);
    const distLf = K.lfeRef / Math.max(K.lfeRef, r.distance);
    const o = occlusion(w, src, lis);
    r.walls = Math.min(o.count, 255);
    r.gain = level * distGain * o.trans;
    r.lowpass = o.cutoff;
    r.lfe = sp[1] * ls * distLf * o.transLf;
    r.path = o.count === 0 ? 0 : 1;
    if (o.count > 0) {
      const mid = [(src[0] + lis[0]) * 0.5, (src[1] + lis[1]) * 0.5, (src[2] + lis[2]) * 0.5];
      const inset = (v, lo, hi) => { const m = Math.min(0.3, 0.5 * (hi - lo)); return clampf(v, lo + m, hi - m); };
      for (const id of w.portals) {
        const bx = w.boxes[id];
        if (!bx || bx.active) continue;
        const ap = [inset(mid[0], bx.mn[0], bx.mx[0]), inset(mid[1], bx.mn[1], bx.mx[1]), inset(mid[2], bx.mn[2], bx.mx[2])];
        const d1 = dist3(src, ap), d2 = dist3(ap, lis), path = d1 + d2;
        if (path > r.distance + K.portalReach || d1 < 1e-3 || d2 < 1e-3) continue;
        const bestPossible = level * (K.ref / Math.max(K.ref, path)) * K.diffraction;
        if (bestPossible <= r.gain) continue;
        if (occlusion(w, src, ap).count !== 0 || occlusion(w, ap, lis).count !== 0) continue;
        const u1 = sub(ap, src).map((x) => x / d1), u2 = sub(lis, ap).map((x) => x / d2);
        const bend = 0.5 + 0.5 * (u1[0] * u2[0] + u1[1] * u2[1] + u1[2] * u2[2]);
        const g = bestPossible * (0.5 + 0.5 * bend);
        if (g <= r.gain) continue;
        r.gain = g;
        r.lowpass = K.clearHz * (0.15 + 0.85 * bend);
        r.lfe = Math.max(r.lfe, sp[1] * ls * (K.lfeRef / Math.max(K.lfeRef, path)));
        r.path = 2;
        r.portal = id;
      }
    }
    r.gain = Math.min(r.gain, 1);
    r.lfe = Math.min(r.lfe, 1);
    return r;
  }

  // A playable cue: the acoustic result plus its start delay in seconds (a
  // ducking sound slams after the 120 ms hitstop; brass lands 0.35 s late).
  function cue(w, kind, src, lis, scale) {
    const r = evaluate(w, src, lis, kind, scale);
    const sp = SOUNDS[kind] || SOUNDS[0];
    const delay = (sp[4] + (sp[3] ? K.duckHoldSub : 0)) / K.subPerSec;
    return { kind, pos: src.slice(0, 3), gain: r.gain, lowpass: r.lowpass, rt60: r.rt60, lfe: r.lfe,
             lfeHz: r.lfeHz, delay, path: r.path, walls: r.walls, ducks: !!sp[3] };
  }
  // A trace cue from the C++ simulation:
  // [tick, kind, x, y, z, gain, lowpass, rt60, lfe, lfeHz, delay_ms, path]
  function cueFromTrace(a) {
    const sp = SOUNDS[a[1]] || SOUNDS[0];
    return { tick: a[0], kind: a[1], pos: [a[2], a[3], a[4]], gain: a[5], lowpass: a[6], rt60: a[7], lfe: a[8],
             lfeHz: a[9], delay: a[10] / 1000, path: a[11], ducks: !!sp[3] };
  }

  // Hitstop gain of the ducked buses `sub` subticks after the trigger
  function duckGainAt(elapsedSub) {
    if (elapsedSub < 0) return 1;
    if (elapsedSub < K.duckHoldSub) return K.duckGain;
    if (elapsedSub >= K.duckHoldSub + K.duckReleaseSub) return 1;
    return K.duckGain + (1 - K.duckGain) * ((elapsedSub - K.duckHoldSub) / K.duckReleaseSub);
  }

  // Supersonic crack geometry (audio::snap_point)
  function snapPoint(origin, dir, head) {
    const l = len3(dir);
    if (l < 1e-6) return null;
    const u = [dir[0] / l, dir[1] / l, dir[2] / l];
    const t = (head[0] - origin[0]) * u[0] + (head[1] - origin[1]) * u[1] + (head[2] - origin[2]) * u[2];
    if (t <= 1) return null;
    const p = [origin[0] + u[0] * t, origin[1] + u[1] * t, origin[2] + u[2] * t];
    const miss = dist3(p, head);
    return miss >= 0.25 && miss <= 2.5 ? { point: p, miss } : null;
  }

  const GFAcoustics = { SOUND, SOUND_NAMES, SOUNDS, MATERIALS, K, BOX, makeWorld, setActive, addPortal,
                        occlusion, firstHit, roomRt60, evaluate, cue, cueFromTrace, duckGainAt, snapPoint };

  // ===========================================================================
  // 2. GFAudio - the WebAudio engine
  // ===========================================================================
  // Mulberry32, Tommy Ettinger's 32-bit generator (2017, dedicated to the public
  // domain under CC0); credited in docs/THIRD_PARTY.md
  function mulberry32(seed) {
    let a = seed >>> 0;
    return function () {
      a = (a + 0x6D2B79F5) >>> 0;
      let t = a;
      t = Math.imul(t ^ (t >>> 15), t | 1);
      t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }
  const dbToGain = (db) => Math.pow(10, db / 20);
  const midiHz = (m) => 440 * Math.pow(2, (m - 69) / 12);

  // ---- the dark drill beat --------------------------------------------------
  // F natural minor, 142 BPM, 16 steps a bar, a four-bar loop:
  //   Fm | Db/F | Bbm | Cm/G - the 808 stays on F1, F1, Bb1, G1 (43.7-58.3 Hz,
  //   inside the 40-60 Hz LFE band) and slides into the next root.
  const DRILL = {
    bpm: 142, stepsPerBar: 16, key: "F minor",
    scalePcs: [5, 7, 8, 10, 0, 1, 3],                 // F G Ab Bb C Db Eb
    roots808: [29, 29, 34, 31],                       // F1 F1 Bb1 G1
    chords: [[53, 56, 60], [49, 53, 56], [46, 49, 53], [48, 51, 55]],   // Fm, Db, Bbm, Cm
    bellScale: [77, 80, 82, 84, 87, 89],              // F5 Ab5 Bb5 C6 Eb6 F6 (minor pentatonic)
  };
  DRILL.step = 60 / DRILL.bpm / 4;                     // one 16th in seconds
  DRILL.bar = DRILL.step * DRILL.stepsPerBar;

  // The in-key note an 808 hops / glides to from `root`: a minor third up
  // while that stays at or under Bb1 (58.3 Hz), else a whole step down - the
  // sub never leaves the 40-60 Hz LFE band.
  const hop = (root) => (root + 3 <= 34 ? root + 3 : root - 2);

  // Deterministic note list for one bar at a heat tier (0 = silence).
  // Event: {step (16ths, may be fractional for rolls), type, note?, vel, dur (16ths), slideTo?}
  function drillPattern(tier, bar) {
    const ev = [];
    tier = Math.max(0, Math.min(6, tier | 0));
    if (tier === 0) return ev;
    const r = mulberry32(0x5C0B10 + bar * 977 + tier * 131);
    const chord = DRILL.chords[bar % 4];
    const root = DRILL.roots808[bar % 4];
    const nextRoot = DRILL.roots808[(bar + 1) % 4];
    // pad: a dark minor chord under everything from tier 1
    ev.push({ step: 0, type: "pad", notes: chord.map((n) => n - 12), vel: 0.22 + 0.03 * tier, dur: 16 });
    // hats: 8ths at tier 1, 16ths with ghost notes from tier 3, rolls from tier 4
    for (let s = 0; s < 16; s++) {
      const onBeat = s % 2 === 0;
      if (tier < 3 && !onBeat) continue;
      const ghost = !onBeat;
      ev.push({ step: s, type: "hat", vel: ghost ? 0.12 + 0.08 * r() : 0.42 + 0.1 * r(), dur: 0.5 });
    }
    if (tier >= 4) {
      // drill rolls: triplet 32nds into beat 3 and the end of the bar
      for (const at of [6, 13]) for (let k = 0; k < 3; k++) ev.push({ step: at + k / 3, type: "hat", vel: 0.3, dur: 0.3, roll: true });
    }
    if (tier >= 5) {
      for (const at of [3, 10]) for (let k = 0; k < 4; k++) ev.push({ step: at + k / 4, type: "hat", vel: 0.26, dur: 0.25, roll: true });
      ev.push({ step: 15, type: "openhat", vel: 0.35, dur: 2 });
    }
    // 808 + kick from tier 2: syncopated drill placement, last note slides
    if (tier >= 2) {
      const steps = [0, 3, 6, 10, 14];
      for (let i = 0; i < steps.length; i++) {
        const s = steps[i];
        const last = i === steps.length - 1;
        const n = (i === 2 && r() < 0.5) ? hop(root) : root;         // a hop off the root
        const e = { step: s, type: "808", note: n, vel: 0.9, dur: last ? 2 : (steps[i + 1] - s) };
        if (last && nextRoot !== root) e.slideTo = nextRoot;
        else if (i === 1) e.slideTo = hop(root);                     // the signature glide
        ev.push(e);
        if (i === 0 || i === 3) ev.push({ step: s, type: "kick", vel: 0.8, dur: 1 });
      }
    }
    // snare / clap on beat 3 (half-time) from tier 3, a late ghost at tier 5+
    if (tier >= 3) {
      ev.push({ step: 8, type: "snare", vel: 0.85, dur: 1 });
      if (tier >= 5 || bar % 2 === 1) ev.push({ step: 15, type: "snare", vel: 0.3, dur: 1 });
    }
    // minor-key stabs on the off-beats from tier 4
    if (tier >= 4) {
      for (const s of [2, 7, 11]) ev.push({ step: s, type: "stab", notes: chord, vel: 0.35 + 0.05 * (tier - 4), dur: 1.5 });
    }
    // an eerie bell line from tier 5
    if (tier >= 5) {
      for (const s of [0, 4, 9, 12]) ev.push({ step: s, type: "bell", note: DRILL.bellScale[Math.floor(r() * DRILL.bellScale.length)], vel: 0.25, dur: 6 });
    }
    // tier 6: a fill on the fourth bar of the loop
    if (tier >= 6 && bar % 4 === 3) for (let s = 12; s < 16; s++) ev.push({ step: s, type: "snare", vel: 0.45 + 0.1 * (s - 12), dur: 0.5 });
    ev.sort((a, b) => a.step - b.step);
    return ev;
  }

  // ---- impulse responses ----------------------------------------------------
  function makeImpulse(ctx, rt60, seed) {
    const sr = ctx.sampleRate;
    const len = Math.max(1, Math.floor(Math.min(4.0, rt60 * 1.1) * sr));
    const buf = ctx.createBuffer(2, len, sr);
    const r = mulberry32(seed);
    const k = 6.907755 / Math.max(0.05, rt60);         // ln(1000): -60 dB at rt60
    for (let c = 0; c < 2; c++) {
      const d = buf.getChannelData(c);
      for (let i = 0; i < len; i++) {
        const t = i / sr;
        d[i] = (r() * 2 - 1) * Math.exp(-k * t) * (t < 0.004 ? t / 0.004 : 1);
      }
      // a few early reflections
      for (let e = 0; e < 6; e++) {
        const at = Math.floor((0.007 + 0.011 * e + 0.004 * r()) * sr);
        if (at < len) d[at] += (0.6 - 0.08 * e) * (r() < 0.5 ? -1 : 1);
      }
    }
    return buf;
  }
  function makeNoise(ctx, seconds, seed, pink) {
    const sr = ctx.sampleRate, len = Math.floor(seconds * sr);
    const buf = ctx.createBuffer(1, len, sr);
    const d = buf.getChannelData(0);
    const r = mulberry32(seed);
    // pink: the row method of Voss and Clarke (1978) on McCartney's schedule.
    // The trailing zeros of i + 1 pick the row to redraw, so row k changes every
    // 2^(k+1) samples, each row an octave slower than the one before; the last
    // row also takes every deeper count, so it runs at the same rate as row 10.
    // With one fresh white sample per step the sum falls about 3 dB per octave.
    // 0.164 brings its RMS to that of the noise beds the mix was balanced on.
    const ROWS = 12, rows = new Float64Array(ROWS);
    let sum = 0;
    if (pink) for (let k = 0; k < ROWS; k++) { rows[k] = r() * 2 - 1; sum += rows[k]; }
    for (let i = 0; i < len; i++) {
      const w = r() * 2 - 1;
      if (!pink) { d[i] = w; continue; }
      const n = i + 1, k = Math.min(31 - Math.clz32(n & -n), ROWS - 1);
      sum -= rows[k]; rows[k] = r() * 2 - 1; sum += rows[k];
      d[i] = (sum + w) * 0.164;
    }
    return buf;
  }
  function makeNWave(ctx) {
    // a supersonic shock wave passing close: +1 then a linear fall to -1 over
    // 0.3 ms (an N-wave that short is mostly energy above 2 kHz), then 0
    const sr = ctx.sampleRate, len = Math.ceil(0.0006 * sr);
    const buf = ctx.createBuffer(1, len, sr);
    const d = buf.getChannelData(0), n = Math.max(2, Math.ceil(0.0003 * sr));
    for (let i = 0; i < len; i++) d[i] = i < n ? 1 - 2 * (i / n) : 0;
    return buf;
  }
  function softClipCurve(drive) {
    const n = 1024, c = new Float32Array(n);
    for (let i = 0; i < n; i++) { const x = (i / (n - 1)) * 2 - 1; c[i] = Math.tanh(x * drive) / Math.tanh(drive); }
    return c;
  }

  // ===========================================================================
  // 2b. Physics and DSP helpers (textbook formulas and published tables only)
  // ===========================================================================
  const C_SOUND = K.speedOfSound;                       // 343 m/s, the same constant as the C++ side
  const P_ATM = 101325;                                 // Pa
  const hashStr = (s) => { let h = 0x811C9DC5; for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 0x01000193) >>> 0; } return h >>> 0; };

  // Absorption of sound in air, ISO 9613-1 (as tabulated in ISO 9613-2 Table 2) at
  // 20 C and 70 % relative humidity, dB per km at the octave centres. Between
  // centres the value is interpolated on log frequency; above 8 kHz it is
  // extrapolated with the f^2 law of classical absorption.
  const AIR_DB_PER_KM = [[63, 0.1], [125, 0.3], [250, 1.1], [500, 2.8], [1000, 5.0], [2000, 9.0], [4000, 22.9], [8000, 76.6]];
  function airDb(f, metres) {
    const T = AIR_DB_PER_KM;
    let a;
    if (f <= T[0][0]) a = T[0][1];
    else if (f >= T[T.length - 1][0]) a = T[T.length - 1][1] * (f / T[T.length - 1][0]) * (f / T[T.length - 1][0]);
    else {
      let i = 0;
      while (f > T[i + 1][0]) i++;
      const u = Math.log(f / T[i][0]) / Math.log(T[i + 1][0] / T[i][0]);
      a = Math.exp(Math.log(T[i][1]) * (1 - u) + Math.log(T[i + 1][1]) * u);
    }
    return a * Math.max(0, metres) / 1000;
  }
  // The frequency at which `metres` of air takes `db` off (bisection on log f).
  function airCutoff(metres, db) {
    if (airDb(20000, metres) < db) return 20000;
    let lo = Math.log(500), hi = Math.log(20000);
    for (let k = 0; k < 40; k++) { const m = 0.5 * (lo + hi); if (airDb(Math.exp(m), metres) < db) lo = m; else hi = m; }
    return Math.exp(0.5 * (lo + hi));
  }

  // Mach-cone geometry for a bullet fired from `origin` along `dir` at `speed`
  // (constant speed: drag over game ranges is ignored). The shock that reaches
  // the listener leaves the trajectory where the ray to the listener makes the
  // angle acos(1/M) with the flight path, i.e. at along-track distance
  //     s = x - h / sqrt(M^2 - 1)
  // (x = listener's along-track distance, h = miss distance). It arrives at
  //     t = s / v + h / (c sin(acos(1/M)))
  // while the muzzle blast arrives at |listener - origin| / c. No crack when
  // the round is subsonic, when s < 0 (listener behind or beside the muzzle,
  // outside the cone) or when the round stopped before reaching s.
  function machCrack(origin, dir, speed, lis, range, c) {
    c = c || C_SOUND;
    const M = speed / c;
    if (!(M > 1.0)) return null;
    const l = len3(dir);
    if (l < 1e-9) return null;
    const u = [dir[0] / l, dir[1] / l, dir[2] / l];
    const w = sub(lis, origin);
    const x = w[0] * u[0] + w[1] * u[1] + w[2] * u[2];
    const h = len3([w[0] - x * u[0], w[1] - x * u[1], w[2] - x * u[2]]);
    const s = x - h / Math.sqrt(M * M - 1);
    if (s < 0 || s > (range === undefined ? 1e9 : range)) return null;
    const p = [origin[0] + u[0] * s, origin[1] + u[1] * s, origin[2] + u[2] * s];
    const dp = dist3(p, lis);
    return { M, s, miss: h, point: p, dp, t: s / speed + dp / c, blastT: len3(w) / c };
  }
  // Whitham's (1952) far-field N-wave of a supersonic projectile of diameter d
  // and length l at miss distance b: duration T and peak overpressure P.
  function whitham(M, d, l, b) {
    const bb = Math.max(0.1, b), m2 = Math.max(1e-6, M * M - 1);
    return { T: 1.82 * M * Math.pow(bb, 0.25) * d / (C_SOUND * Math.pow(m2, 0.375) * Math.pow(l, 0.25)),
             P: 0.53 * P_ATM * Math.pow(m2, 0.125) * d / (Math.pow(bb, 0.75) * Math.pow(l, 0.25)) };
  }

  // ITU-R BS.1770 K-weighting at any sample rate. The standard publishes the
  // filter only as two biquads at 48 kHz: a high shelf (about +4 dB above
  // 1.7 kHz, the head) and the RLB high-pass. Each is taken back to the
  // second-order analogue section that a prewarped bilinear transform turns
  // into it, then discretised again at fs with the same transform.
  //   Section:  H(s) = (Vh s^2 + Vb (s/Q) + 1) / (s^2 + s/Q + 1),  s = jf/f0
  //   Transform: s = (1/K)(1 - z^-1)/(1 + z^-1),  K = tan(pi f0 / fs)
  // Expanding gives, with a0 = 1 + K/Q + K^2 (denominator normalised):
  //   a1 = 2(K^2 - 1)/a0          a2 = (1 - K/Q + K^2)/a0
  //   b0 = (Vh + Vb K/Q + K^2)/a0  b1 = 2(K^2 - Vh)/a0  b2 = (Vh - Vb K/Q + K^2)/a0
  // and those invert in closed form:
  //   1 + a1 + a2 = 4K^2/a0,  1 - a1 + a2 = 4/a0,  1 - a2 = 2K/(Q a0)
  //   b0 - b1 + b2 = 4Vh/a0,  b0 - b2 = 2 Vb K/(Q a0)
  // The RLB high-pass is the same section with Vh = 1, Vb = 0 and no "+ 1"
  // term; BS.1770 keeps its numerator at the unnormalised [1, -2, 1].
  // tools/ci/check_audio.js checks the 48 kHz coefficients come back exactly
  // and that 44.1 kHz gives the same response.
  const BS1770_48K = {
    shelf: { b: [1.53512485958697, -2.69169618940638, 1.19839281085285], a: [1, -1.69065929318241, 0.73248077421585] },
    hp: { b: [1, -2, 1], a: [1, -1.99004745483398, 0.99007225036621] },
  };
  function sectionOf(c, fsRef) {
    const a1 = c.a[1], a2 = c.a[2];
    const a0 = 4 / (1 - a1 + a2), K = Math.sqrt((1 + a1 + a2) / (1 - a1 + a2));
    const Q = 2 * K / ((1 - a2) * a0);
    const [b0, b1, b2] = c.b;
    return { f0: fsRef * Math.atan(K) / Math.PI, Q, Vh: (b0 - b1 + b2) * a0 / 4, Vb: (b0 - b2) * a0 * Q / (2 * K) };
  }
  const K_SECTIONS = { shelf: sectionOf(BS1770_48K.shelf, 48000), hp: sectionOf(BS1770_48K.hp, 48000) };
  function kWeighting(fs) {
    const s = K_SECTIONS.shelf, h = K_SECTIONS.hp;
    let K = Math.tan(Math.PI * s.f0 / fs), a0 = 1 + K / s.Q + K * K;
    const shelf = { b: [(s.Vh + s.Vb * K / s.Q + K * K) / a0, 2 * (K * K - s.Vh) / a0, (s.Vh - s.Vb * K / s.Q + K * K) / a0],
                    a: [1, 2 * (K * K - 1) / a0, (1 - K / s.Q + K * K) / a0] };
    K = Math.tan(Math.PI * h.f0 / fs); a0 = 1 + K / h.Q + K * K;
    const hp = { b: [1, -2, 1], a: [1, 2 * (K * K - 1) / a0, (1 - K / h.Q + K * K) / a0] };
    return { shelf, hp, sections: K_SECTIONS };
  }
  // BS.1770-4 channel weight for a loudspeaker at azimuth / elevation (deg)
  const bs1770Weight = (az, el) => (Math.abs(el) < 30 && Math.abs(az) >= 60 && Math.abs(az) <= 120 ? 1.41 : 1.0);

  // Two-dimensional vector-base amplitude panning (Pulkki 1997) over a ring of
  // speakers: the pair that brackets the azimuth, gains from the inverse of
  // the pair's direction matrix, normalised to constant power.
  function vbapRing(ring, azDeg) {
    const g = new Float64Array(ring.length);
    if (!ring.length) return g;
    if (ring.length === 1) { g[0] = 1; return g; }
    const order = ring.map((s, i) => i).sort((a, b) => ring[a].az - ring[b].az);
    const px = Math.sin(azDeg * Math.PI / 180), py = Math.cos(azDeg * Math.PI / 180);
    for (let k = 0; k < order.length; k++) {
      const ia = order[k], ib = order[(k + 1) % order.length];
      const a = ring[ia].az * Math.PI / 180, b = ring[ib].az * Math.PI / 180;
      const ax = Math.sin(a), ay = Math.cos(a), bx = Math.sin(b), by = Math.cos(b);
      const det = ax * by - ay * bx;
      if (Math.abs(det) < 1e-9) continue;
      const ga = (px * by - py * bx) / det, gb = (py * ax - px * ay) / det;
      if (ga >= -1e-9 && gb >= -1e-9) {
        const n = Math.hypot(ga, gb) || 1;
        g[ia] = Math.max(0, ga) / n; g[ib] = Math.max(0, gb) / n;
        return g;
      }
    }
    let best = 0, bd = 1e9;                       // outside every arc (cannot happen for a closed ring)
    ring.forEach((s, i) => { const d = Math.abs(((azDeg - s.az + 540) % 360) - 180); if (d < bd) { bd = d; best = i; } });
    g[best] = 1;
    return g;
  }

  // Every Q in this file is the linear quality factor (0.7071 = Butterworth,
  // 0.5 = two real poles). Web Audio reads a lowpass / highpass Q as a
  // resonance in dB (alpha = sin(w0) / (2 * 10^(Q/20))) and every other type's
  // Q as linear, so this converts for those two types.
  const qParam = (type, q) => (type === "lowpass" || type === "highpass" ? 20 * Math.log10(q) : q);

  // ---- output layouts ---------------------------------------------------------
  // Channel order: 5.1 is the Web Audio order (L R C LFE SL SR). Web Audio does
  // not define 7.1 or 7.1.4, so those use the Windows WAVEFORMATEXTENSIBLE
  // order (FL FR FC LFE BL BR SL SR TFL TFR TBL TBR); the OS / driver decides
  // what reaches which speaker.
  const SPK = (ch, name, az, el) => ({ ch, name, az, el: el || 0 });
  const LAYOUTS = {
    headphones: { id: "headphones", label: "Headphones (HRTF binaural)", channels: 2, renderer: "hrtf", names: ["L", "R"] },
    stereo: { id: "stereo", label: "Stereo speakers", channels: 2, renderer: "equalpower", names: ["L", "R"] },
    "5.1": { id: "5.1", label: "5.1 surround", channels: 6, renderer: "vbap", lfe: 3, names: ["L", "R", "C", "LFE", "SL", "SR"],
             speakers: [SPK(0, "L", -30), SPK(1, "R", 30), SPK(2, "C", 0), SPK(4, "SL", -110), SPK(5, "SR", 110)] },
    "7.1": { id: "7.1", label: "7.1 surround", channels: 8, renderer: "vbap", lfe: 3, names: ["L", "R", "C", "LFE", "BL", "BR", "SL", "SR"],
             speakers: [SPK(0, "L", -30), SPK(1, "R", 30), SPK(2, "C", 0), SPK(4, "BL", -150), SPK(5, "BR", 150), SPK(6, "SL", -90), SPK(7, "SR", 90)] },
    "7.1.4": { id: "7.1.4", label: "7.1.4 object-to-speaker (height layer)", channels: 12, renderer: "vbap", lfe: 3,
               names: ["L", "R", "C", "LFE", "BL", "BR", "SL", "SR", "TFL", "TFR", "TBL", "TBR"],
               speakers: [SPK(0, "L", -30), SPK(1, "R", 30), SPK(2, "C", 0), SPK(4, "BL", -150), SPK(5, "BR", 150), SPK(6, "SL", -90), SPK(7, "SR", 90),
                          SPK(8, "TFL", -45, 45), SPK(9, "TFR", 45, 45), SPK(10, "TBL", -135, 45), SPK(11, "TBR", 135, 45)] },
  };
  const OUTPUT_IDS = ["headphones", "stereo", "5.1", "7.1", "7.1.4"];
  // The mode a device gets: "auto" picks the widest layout the destination can
  // carry; on two channels it picks headphones because a browser cannot tell
  // headphones from speakers.
  function resolveOutput(req, maxCh) {
    const max = maxCh > 0 ? maxCh : 2;
    const auto = max >= 12 ? "7.1.4" : max >= 8 ? "7.1" : max >= 6 ? "5.1" : "headphones";
    let id = LAYOUTS[req] ? req : auto, note = "";
    if (LAYOUTS[id].channels > max) {
      const fit = max >= 8 ? "7.1" : max >= 6 ? "5.1" : "headphones";
      note = `${LAYOUTS[id].label} needs ${LAYOUTS[id].channels} output channels; this device offers ${max}, so it renders ${LAYOUTS[fit].label}`;
      id = fit;
    }
    const L = LAYOUTS[id];
    const height = id === "7.1.4" ? "real height layer (4 top speakers)"
      : L.renderer === "hrtf" ? "elevation from the HRTF (generic head, quality varies by listener)"
      : L.renderer === "vbap" ? "no height speakers: elevated objects are folded into the ear-level ring"
      : "stereo speakers carry no elevation: heights are folded into left/right";
    return { id, layout: L, note, height, requested: req || "auto", auto };
  }

  // ===========================================================================
  // 2c. Weapon profiles - physically motivated gunshot synthesis
  // ===========================================================================
  // v (m/s) muzzle velocity, d / l (m) projectile diameter / length for the
  // Whitham crack, P1 (Pa) approximate peak muzzle-blast overpressure at 1 m
  // (open-literature magnitudes, rounded), T (ms) positive-phase duration and b
  // the decay of the Friedlander pulse p(t) = (1 - t/T) e^(-b t / T), rise (ms)
  // the onset (a suppressor stretches it), jet* the turbulent gas jet, boom*
  // the low-frequency bore / gas-expansion component, sub [peak, seconds] the
  // LFE thump (a muzzle blast's low end is gone in tens of milliseconds, so a
  // pistol gets a short light one and a suppressor almost none), mech the
  // action, casing the brass. Levels are mixed at half the physical difference
  // to the class reference so a pistol still reads next to a rifle.
  const CASINGS = {                                    // decays: 1/e time of each bar mode (s)
    brass9: { f0: 5600, ratios: [1, 2.76, 5.4], decays: [0.008, 0.005, 0.003], level: 0.55 },
    brass45: { f0: 4700, ratios: [1, 2.76, 5.4], decays: [0.009, 0.0055, 0.003], level: 0.6 },
    brass556: { f0: 3150, ratios: [1, 2.76, 5.4], decays: [0.012, 0.007, 0.004], level: 0.7 },
    brass762: { f0: 2650, ratios: [1, 2.76, 5.4], decays: [0.014, 0.008, 0.0045], level: 0.8 },
    brass127: { f0: 1500, ratios: [1, 2.76, 5.4], decays: [0.022, 0.012, 0.006], level: 1.0 },
    brass30: { f0: 1050, ratios: [1, 2.76, 5.4], decays: [0.03, 0.015, 0.008], level: 1.0 },
    hull12: { f0: 1150, ratios: [1, 2.31, 4.1], decays: [0.006, 0.004, 0.003], level: 0.75, dull: true },
  };
  // Floor materials (GFAcoustics indices): coefficient of restitution of brass
  // on it, how much it damps the case ring, its own plate modes, grit.
  const SURFACES = [
    { name: "glass", e: 0.7, damp: 1.0, modes: [[4300, 0.02, 0.3], [6900, 0.012, 0.2]], grit: 0.05 },
    { name: "drywall", e: 0.42, damp: 0.45, modes: [[310, 0.015, 0.4]], grit: 0.25 },
    { name: "concrete", e: 0.62, damp: 1.0, modes: [], grit: 0.18 },
    { name: "steel", e: 0.76, damp: 1.0, modes: [[640, 0.05, 0.3], [1520, 0.035, 0.25], [2730, 0.025, 0.2]], grit: 0.08 },
    { name: "bedrock", e: 0.5, damp: 0.6, modes: [], grit: 0.3 },
  ];
  // Modal impact sets for the actions: [Hz, decay (s, to 1/e), amplitude]
  const MODESETS = {
    slideBack: { modes: [[2350, 0.014, 1], [3720, 0.010, 0.7], [5870, 0.006, 0.5], [8100, 0.004, 0.3]], click: 0.4 },
    slideHome: { modes: [[1850, 0.018, 1], [3100, 0.012, 0.6], [4950, 0.008, 0.4]], click: 0.5 },
    boltBack: { modes: [[1450, 0.025, 1], [2650, 0.016, 0.6], [4200, 0.010, 0.35]], click: 0.4 },
    boltHome: { modes: [[1600, 0.020, 1], [2900, 0.014, 0.6], [4700, 0.009, 0.4]], click: 0.6 },
    unlock: { modes: [[3300, 0.006, 1], [5200, 0.004, 0.5]], click: 0.3 },
    spring: { modes: [[1180, 0.055, 1], [2290, 0.035, 0.4]], click: 0.05 },
    boltHeavy: { modes: [[900, 0.040, 1], [1700, 0.025, 0.6], [2900, 0.015, 0.3]], click: 0.6 },
    breech: { modes: [[700, 0.040, 1], [1350, 0.028, 0.6], [2300, 0.016, 0.3]], click: 0.7 },
    pumpBack: { modes: [[1300, 0.022, 1], [2500, 0.014, 0.6], [4100, 0.008, 0.3]], click: 0.6, rail: [0.045, 2200] },
    pumpHome: { modes: [[1150, 0.030, 1], [2200, 0.018, 0.6], [3600, 0.010, 0.35]], click: 0.7, rail: [0.035, 1900] },
  };
  // Action timelines: [ms after the shot, level, modeset]
  const ACTIONS = {
    pistol: [[5.5, 1.0, "slideBack"], [19, 0.85, "slideHome"]],
    pistol45: [[6.5, 1.0, "slideBack"], [23, 0.9, "slideHome"]],
    smg: [[7, 0.8, "boltBack"], [38, 1.0, "boltHome"]],
    carbine: [[4, 0.45, "unlock"], [27, 0.22, "spring"], [64, 1.0, "boltHome"]],
    rifle: [[5, 0.5, "unlock"], [30, 0.3, "spring"], [70, 1.0, "boltHome"]],
    hmg: [[8, 0.6, "unlock"], [95, 1.0, "boltHeavy"]],
    minigun: [[12, 0.5, "boltBack"]],
    autocannon: [[60, 1.0, "breech"]],
    pump: [[330, 0.9, "pumpBack"], [520, 1.0, "pumpHome"]],
  };
  const W_ = (o) => Object.assign({ v: 0, d: 0.009, l: 0.015, P1: 2000, T: 0.6, b: 1.3, rise: 0, jetHz: 1500, jetQ: 0.8, jetMs: 20, jet: 0.5,
                                    boomHz: 0, boomMs: 0, boom: 0, sub: [0.5, 0.1], mech: null, casing: null, suppressed: false, supDb: 0 }, o);
  const WEAPONS = {
    "pistol-9": W_({ label: "9 mm pistol", sub: [0.32, 0.07], kind: 1, v: 360, d: 0.009, l: 0.0155, P1: 2000, T: 0.55, jetHz: 1500, jetMs: 16, jet: 0.55, mech: "pistol", casing: "brass9" }),
    "pistol-9-suppressed": W_({ label: "9 mm suppressed (subsonic)", sub: [0.05, 0.06], kind: 2, v: 300, d: 0.009, l: 0.0165, P1: 2000, T: 0.9, b: 1.1, rise: 0.35,
                                jetHz: 1100, jetQ: 1.1, jetMs: 30, jet: 0.45, mech: "pistol", casing: "brass9", suppressed: true, supDb: -25 }),
    "pistol-45": W_({ label: ".45 ACP pistol (subsonic)", sub: [0.38, 0.08], kind: 1, v: 255, d: 0.0115, l: 0.017, P1: 1600, T: 0.7, b: 1.2, jetHz: 1050, jetMs: 20, jet: 0.6, mech: "pistol45", casing: "brass45" }),
    "smg-9": W_({ label: "9 mm SMG", sub: [0.32, 0.07], kind: 1, v: 390, d: 0.009, l: 0.0155, P1: 2200, T: 0.6, jetHz: 1300, jetMs: 18, jet: 0.55, mech: "smg", casing: "brass9" }),
    "carbine-556": W_({ label: "5.56 mm carbine", sub: [0.6, 0.12], kind: 1, v: 900, d: 0.0057, l: 0.023, P1: 4000, T: 0.45, b: 1.4, jetHz: 2100, jetMs: 24, jet: 0.6, mech: "carbine", casing: "brass556" }),
    "rifle-762": W_({ label: "7.62 mm rifle", sub: [0.7, 0.14], kind: 1, v: 830, d: 0.00782, l: 0.029, P1: 4500, T: 0.6, jetHz: 1600, jetMs: 30, jet: 0.6, mech: "rifle", casing: "brass762" }),
    "hmg-127": W_({ label: "12.7 mm heavy MG", sub: [0.9, 0.2], kind: 1, v: 890, d: 0.0129, l: 0.058, P1: 9000, T: 1.0, jetHz: 900, jetMs: 45, jet: 0.6, boomHz: 70, boomMs: 120, boom: 0.35, mech: "hmg", casing: "brass127" }),
    "shotgun-12": W_({ label: "12 ga shotgun (00 buck)", sub: [0.9, 0.22], kind: 3, v: 400, d: 0.0084, l: 0.0084, P1: 3200, T: 1.3, b: 1.0, jetHz: 650, jetQ: 0.7, jetMs: 40, jet: 0.7,
                       boomHz: 95, boomMs: 90, boom: 0.5, mech: "pump", casing: "hull12" }),
    "launcher-40": W_({ label: "40 mm grenade launcher", sub: [0.7, 0.25], kind: 4, v: 76, P1: 1200, T: 2.6, b: 1.1, rise: 0.15, jetHz: 320, jetMs: 50, jet: 0.5, boomHz: 150, boomMs: 110, boom: 0.6 }),
    "minigun-762": W_({ label: "7.62 mm minigun", sub: [0.6, 0.12], kind: 1, v: 850, d: 0.00782, l: 0.029, P1: 4500, T: 0.6, jetHz: 1500, jetMs: 22, jet: 0.55, mech: "minigun", casing: "brass762" }),
    "autocannon-30": W_({ label: "30 mm autocannon", sub: [1.0, 0.25], kind: 4, v: 1000, d: 0.03, l: 0.12, P1: 12000, T: 1.8, b: 1.1, jetHz: 520, jetMs: 60, jet: 0.6, boomHz: 60, boomMs: 140, boom: 0.5, mech: "autocannon", casing: "brass30" }),
    "cannon-120": W_({ label: "120 mm tank gun (APFSDS)", sub: [1.0, 0.45], kind: 4, v: 1600, d: 0.027, l: 0.57, P1: 30000, T: 6, b: 0.9, jetHz: 180, jetMs: 160, jet: 0.7, boomHz: 38, boomMs: 320, boom: 0.8 }),
    "rockets-70": W_({ label: "70 mm rockets", sub: [0.5, 0.3], kind: 4, v: 0, P1: 2500, T: 3, b: 1.0, rise: 1.5, jetHz: 900, jetQ: 0.5, jetMs: 650, jet: 0.9, motor: true }),
    "flashbang": W_({ label: "flashbang", sub: [0.8, 0.2], kind: 14, v: 0, P1: 6000, T: 1.5, b: 1.0, jetHz: 1200, jetMs: 30, jet: 0.4, boomHz: 80, boomMs: 80, boom: 0.4 }),
  };
  Object.keys(WEAPONS).forEach((id) => { WEAPONS[id].id = id; });
  // the SOUND kinds of src/audio/acoustics.hpp onto profiles (replay cues and
  // any cue without an explicit weapon), and the studio's LIVE_WEAPONS
  const KIND_WEAPON = { 1: "carbine-556", 2: "pistol-9-suppressed", 3: "shotgun-12", 4: "launcher-40", 14: "flashbang" };
  const LIVE_WEAPON_PROFILE = {
    "9mm-suppressed": "pistol-9-suppressed", "smg-9": "smg-9", "45-sidearm": "pistol-45", "12ga-breacher": "shotgun-12",
    "40mm-gl": "launcher-40", "interceptor-minigun": "minigun-762", "apc-autocannon": "autocannon-30", "tank-120mm": "cannon-120",
    "apache-rockets": "rockets-70", "technical-hmg": "hmg-127",
  };
  const CLASS_REF = { 1: "carbine-556", 2: "pistol-9", 3: "shotgun-12", 4: "launcher-40", 14: "flashbang" };
  // Absolute game level of a profile's unsuppressed blast at 1 m: the class's
  // acoustics level trimmed by half the physical difference to the reference.
  function profileLevel(P) {
    const cls = P.suppressed ? 2 : P.kind;
    const ref = WEAPONS[CLASS_REF[cls === 2 ? 2 : P.kind]] || P;
    const base = SOUNDS[cls === 2 ? 1 : P.kind][0];
    const trim = clampf(0.5 * 20 * Math.log10(P.P1 / ref.P1), -4, 4);
    return base * Math.pow(10, trim / 20);
  }

  // A two-pole resonator / RBJ biquad used by the offline kernel synthesis
  function biquadCoefs(type, f, q, fs) {
    const w = 2 * Math.PI * Math.min(f, fs * 0.45) / fs, cs = Math.cos(w), al = Math.sin(w) / (2 * q);
    let b0, b1, b2;
    if (type === "bp") { b0 = al; b1 = 0; b2 = -al; }
    else if (type === "lp") { b0 = (1 - cs) / 2; b1 = 1 - cs; b2 = b0; }
    else { b0 = (1 + cs) / 2; b1 = -(1 + cs); b2 = b0; }
    const a0 = 1 + al;
    return [b0 / a0, b1 / a0, b2 / a0, -2 * cs / a0, (1 - al) / a0];
  }
  function runBiquad(x, c) {
    let x1 = 0, x2 = 0, y1 = 0, y2 = 0;
    for (let i = 0; i < x.length; i++) {
      const v = x[i], y = c[0] * v + c[1] * x1 + c[2] * x2 - c[3] * y1 - c[4] * y2;
      x2 = x1; x1 = v; y2 = y1; y1 = y; x[i] = y;
    }
    return x;
  }
  // exact damped sinusoid by recursion: y[n] = 2 r cos(w) y[n-1] - r^2 y[n-2]
  function addMode(d, start, f, tau, amp, fs, phase) {
    if (!(f > 0) || f >= fs / 2) return;
    const w = 2 * Math.PI * f / fs, r = Math.exp(-1 / (tau * fs)), c2 = 2 * r * Math.cos(w), r2 = r * r;
    const n = Math.min(d.length - start, Math.ceil(tau * fs * 7));
    let y1 = amp * Math.sin(phase - w) / r, y2 = amp * Math.sin(phase - 2 * w) / (r * r);
    for (let i = 0; i < n; i++) { const y = c2 * y1 - r2 * y2; d[start + i] += y; y2 = y1; y1 = y; }
  }
  function normalizePeak(d, peak) {
    let m = 0;
    for (let i = 0; i < d.length; i++) m = Math.max(m, Math.abs(d[i]));
    if (m > 0) { const k = peak / m; for (let i = 0; i < d.length; i++) d[i] *= k; }
    return d;
  }

  // Muzzle blast kernel: Friedlander pulse + turbulent jet + low boom (+ motor
  // for rockets), DC-blocked and normalised to a peak of 1.
  function blastKernelData(fs, P, variant) {
    const r = mulberry32(hashStr(P.id) ^ Math.imul(variant + 1, 0x9E3779B1));
    const T = P.T / 1000 * (1 + 0.08 * (r() - 0.5)), b = P.b * (1 + 0.1 * (r() - 0.5));
    const jetS = P.jetMs / 1000 * (1 + 0.1 * (r() - 0.5)), boomS = P.boomMs / 1000;
    const secs = Math.max(0.06, 14 * T, jetS * 1.2, boomS * 1.2) + 0.01;
    const n = Math.ceil(secs * fs), d = new Float32Array(n);
    const rise = Math.max(1 / fs, (P.rise || 0) / 1000);
    for (let i = 0; i < n; i++) {
      const t = i / fs;
      if (t > 14 * T) break;
      const e = t < rise ? 0.5 - 0.5 * Math.cos(Math.PI * t / rise) : 1;
      d[i] += e * (1 - t / T) * Math.exp(-b * t / T);
    }
    if (P.jet > 0) {
      const jet = new Float32Array(n);
      for (let i = 0; i < n; i++) jet[i] = r() * 2 - 1;
      runBiquad(jet, biquadCoefs("bp", P.jetHz * (1 + 0.1 * (r() - 0.5)), P.jetQ, fs));
      const at = P.motor ? 0.08 : 0.0003;
      for (let i = 0; i < n; i++) {
        const t = i / fs;
        const env = (t < at ? t / at : 1) * (P.motor ? (t < jetS * 0.7 ? 1 : Math.exp(-6.9 * (t - jetS * 0.7) / (jetS * 0.3))) : Math.exp(-6.9 * t / jetS));
        d[i] += 2.2 * P.jet * jet[i] * env;
      }
    }
    if (P.boom > 0 && P.boomHz > 0) {
      let ph = 0;
      for (let i = 0; i < n; i++) {
        const t = i / fs, f = P.boomHz * (1 + 0.15 * Math.exp(-t / 0.02));
        ph += 2 * Math.PI * f / fs;
        d[i] += P.boom * Math.sin(ph) * Math.min(1, t / 0.002) * Math.exp(-6.9 * t / boomS);
      }
    }
    // DC blocker (one-pole high-pass at ~20 Hz)
    const a = Math.exp(-2 * Math.PI * 20 / fs);
    let px = 0, py = 0;
    for (let i = 0; i < n; i++) { const y = d[i] - px + a * py; px = d[i]; py = y; d[i] = y; }
    return normalizePeak(d, 1);
  }
  // Mechanical action kernel: modal impacts on the profile's timeline
  function mechKernelData(fs, P, variant) {
    const tl = ACTIONS[P.mech];
    if (!tl) return null;
    const r = mulberry32(hashStr(P.id + ":mech") ^ Math.imul(variant + 7, 0x85EBCA6B));
    const last = tl[tl.length - 1][0] / 1000;
    const n = Math.ceil((last + 0.25) * fs), d = new Float32Array(n);
    for (const [ms, lvl, set] of tl) {
      const M = MODESETS[set];
      const at = Math.max(0, Math.round((ms / 1000) * (1 + 0.04 * (r() - 0.5)) * fs));
      if (M.rail) {                                   // the fore-end sliding on its rails
        const rn = Math.round(M.rail[0] * fs), seg = new Float32Array(rn);
        for (let i = 0; i < rn; i++) seg[i] = (r() * 2 - 1) * Math.sin(Math.PI * i / rn);
        runBiquad(seg, biquadCoefs("bp", M.rail[1], 1.2, fs));
        const st = Math.max(0, at - rn);
        for (let i = 0; i < rn && st + i < n; i++) d[st + i] += 0.5 * lvl * seg[i];
      }
      for (const [f, tau, amp] of M.modes) addMode(d, at, f * (1 + 0.03 * (r() - 0.5)), tau, lvl * amp, fs, r() * Math.PI * 2);
      const cn = Math.max(2, Math.round(0.0004 * fs));
      for (let i = 0; i < cn && at + i < n; i++) d[at + i] += lvl * M.click * (r() * 2 - 1) * (1 - i / cn);
    }
    return normalizePeak(d, 1);
  }
  // Brass (or a shotgun hull) bouncing on a floor material: each bounce excites
  // the case's free-free bar modes (and a steel / glass floor's own modes);
  // flight times shrink by the coefficient of restitution.
  function casingData(fs, cas, surf, rand) {
    const e = surf.e, bounces = surf.e > 0.7 ? 5 : surf.e > 0.55 ? 4 : 3;
    let dt = 0.09 * (e / 0.62), t = 0, amp = 1;
    const times = [];
    for (let k = 0; k < bounces; k++) { times.push([t, amp]); t += dt; dt *= e; amp *= e; }
    const n = Math.ceil((t + 0.25) * fs), d = new Float32Array(n);
    const f0 = cas.f0 * (0.95 + 0.1 * rand());
    for (const [tt, a] of times) {
      const at = Math.round(tt * fs);
      for (let m = 0; m < cas.ratios.length; m++) {
        addMode(d, at, f0 * cas.ratios[m] * (1 + 0.01 * (rand() - 0.5)), cas.decays[m] * surf.damp, a * [0.5, 0.3, 0.18][m], fs, rand() * 6.283);
      }
      for (const [f, tau, ma] of surf.modes) addMode(d, at, f * (1 + 0.02 * (rand() - 0.5)), tau, a * ma * 0.5, fs, rand() * 6.283);
      const cn = Math.round(0.0008 * fs);
      for (let i = 0; i < cn && at + i < n; i++) d[at + i] += a * (surf.grit + (cas.dull ? 0.3 : 0)) * (rand() * 2 - 1) * (1 - i / cn);
    }
    return d;
  }

  // ===========================================================================
  // 2d. The bus layout of the mixer
  // ===========================================================================
  // kind: object = positional sounds rendered by the object renderer (N
  // channels); bed = stereo beds; return = the reverb return; lfe = the
  // low-frequency effects bus. legacy = the node name the bus input had before
  // the mixer existed (gate 25 still looks for it).
  const BUS_DEFS = [
    { id: "music", label: "MUSIC", kind: "bed", node: "music", flat: -5.19 },
    { id: "ambient", label: "AMBIENT", kind: "bed", node: "ambient", flat: -6.02 },
    { id: "sfx", label: "SFX", kind: "object", node: "sfx", flat: -0.92 },
    { id: "weapons", label: "WEAPONS", kind: "object", node: "weapons", flat: -0.92 },
    { id: "voice", label: "VOICE", kind: "object", node: "voice", flat: 0 },
    { id: "ui", label: "UI", kind: "bed", node: "ui", flat: -8 },
    { id: "reverb", label: "REVERB", kind: "return", node: "reverb_return", flat: -4.44 },
    { id: "lfe", label: "LFE", kind: "lfe", node: "lfe", flat: 0 },
  ];
  const BUS_IDS = BUS_DEFS.map((b) => b.id);
  // every sound kind onto its bus: gunfire, brass, cracks and blasts are
  // weapons; the radio is voice; bodies, vehicles and structures are sfx
  const KIND_BUS = { 1: "weapons", 2: "weapons", 3: "weapons", 4: "weapons", 5: "weapons", 10: "weapons", 11: "weapons", 14: "weapons",
                     12: "voice", 6: "sfx", 7: "sfx", 8: "sfx", 9: "sfx", 13: "sfx" };
  const GUN_KINDS = { 1: true, 2: true, 3: true, 4: true };

  // The automatic-mix rules the engine applies when a sound starts (all of
  // them sample-accurate and seeded, so an offline render is repeatable).
  const AUTO_RULES = {
    weaponDuck: { music: [-4, -6], ambient: [-3, -5], attack: 0.010, hold: 0.12, release: 0.6 },   // dB = (base + extra * a) * a, a = audibility 0..1
    voiceDuck: { music: -10, ambient: -8, weapons: -3, attack: 0.04, release: 0.45 },
    carve: { music: -6, ambient: -3, hz: 350, q: 1.0, tauAttack: 0.05, tauRelease: 1.2, k: 2.5 },  // low-mid carve vs combat density
    harsh: { weapons: -4, hz: 3200, q: 1.2, tauAttack: 0.004, tauRelease: 0.25, k: 3.0 },          // tame overlapping transients
    audible: 0.1,                                   // audibility under this (-36 dBFS peak at the ears) triggers nothing
    hrtfBudget: 28, maxObjects: 96,
  };
  // Compressor make-up per the Web Audio spec: the node itself applies
  // (1 / curve(0 dBFS))^0.6. The knee is browser-defined; a quadratic knee
  // from threshold to threshold + knee approximates it.
  function autoMakeupDb(T, R, Kn) {
    if (T >= 0 || R <= 1) return 0;
    let y0;
    if (Kn > 0 && T + Kn >= 0) y0 = (1 / R - 1) * T * T / (2 * Kn);
    else { const ke = T + Kn, yk = Kn > 0 ? T + Kn * (1 + 1 / R) / 2 : T; y0 = yk + (0 - ke) / R; }
    return -0.6 * y0;
  }

  // ===========================================================================
  // 2e. The engine
  // ===========================================================================
  // opts: {output: "auto"|"headphones"|"stereo"|"5.1"|"7.1"|"7.1.4",
  //        surround / panning (legacy: surround true = 5.1, panning "HRTF" =
  //        headphones, "equalpower" = stereo, "none" = no panning),
  //        mix: "default" (the GFMixer model when it is loaded) | "flat"
  //        (unity strips, compressors at 1:1, no automatic mixing) | a resolved
  //        mix from GFMixer.resolve, seed, world (GFAcoustics world for the
  //        ground / wall image sources and the indoor-outdoor test),
  //        propagation (default true: positional sounds arrive distance / 343 s late)}
  function createEngine(ctx, opts) {
    opts = opts || {};
    const E = { ctx, graphNodes: [], graphEdges: [], voices: 0, played: Object.create(null), lastCue: null,
                ducks: 0, lastDuckAt: -1, heatTier: 0, muted: false, listener: { pos: [0, 1.6, 0], yaw: 0 },
                world: opts.world || null, propagation: opts.propagation !== false, objects: [], hrtfLive: 0 };
    const seedR = mulberry32(opts.seed || 0x2B17DF00);
    const named = (n, name, kind) => { n.__gf = name; E.graphNodes.push({ name, kind }); return n; };
    const link = (a, b, out, inp) => {
      if (inp !== undefined) a.connect(b, out || 0, inp); else if (out) a.connect(b, out); else a.connect(b);
      E.graphEdges.push([a.__gf || "?", b.__gf || (b === ctx.destination ? "destination" : "?"), inp === undefined ? -1 : inp]);
    };
    const dest = ctx.destination;
    // ---- output mode ----
    let req = opts.output;
    if (!req) {
      if (opts.surround === true) req = "5.1";
      else if (opts.surround === false || opts.panning) req = opts.panning === "equalpower" || opts.panning === "none" ? "stereo" : "headphones";
      else req = "auto";
    }
    const out = resolveOutput(req, dest.maxChannelCount);
    const LAY = out.layout, N = LAY.channels;
    E.output = out; E.channels = N; E.surround = N >= 6;
    E.renderer = opts.panning === "none" ? "none" : LAY.renderer;
    if (N > 2) {
      dest.channelCount = N;
      dest.channelCountMode = "explicit";
      dest.channelInterpretation = "discrete";
    }
    const ear = (LAY.speakers || []).filter((s) => s.el === 0), top = (LAY.speakers || []).filter((s) => s.el > 0);
    const PAIRS = [];
    if (N > 2) { PAIRS.push([0, 1], [2]); for (let c = 4; c + 1 < N; c += 2) PAIRS.push([c, c + 1]); }
    const BUS_LAT = 0.006;                               // Chromium's DynamicsCompressor look-ahead
    E.rand = seedR;
    // AudioParam write: exact at build time, smoothed (and then pinned exactly) live
    function setP(p, v, tau) {
      const now = ctx.currentTime;
      if (now <= 0) { p.cancelScheduledValues(0); p.setValueAtTime(v, 0); return; }
      p.cancelScheduledValues(now);
      p.setTargetAtTime(v, now, tau || 0.012);
      p.setValueAtTime(v, now + (tau || 0.012) * 9);
    }
    E.setP = setP;
    const dbg = (db) => (db === -Infinity || db <= -120 ? 0 : dbToGain(db));
    const gainN = (name, chans, interp) => {
      const g = named(ctx.createGain(), name, "gain");
      if (chans) { g.channelCount = chans; g.channelCountMode = "explicit"; g.channelInterpretation = interp || "discrete"; }
      return g;
    };
    const biq = (name, type, f, q, gdb) => {
      const b = named(ctx.createBiquadFilter(), name, type);
      b.type = type; b.frequency.value = f; b.Q.value = qParam(type, q || Math.SQRT1_2); if (gdb !== undefined) b.gain.value = gdb;
      return b;
    };
    const comp = (name) => {
      const c = named(ctx.createDynamicsCompressor(), name, "compressor");
      c.threshold.value = 0; c.ratio.value = 1; c.knee.value = 0; c.attack.value = 0.003; c.release.value = 0.15;
      return c;
    };
    // A meter reads every channel on its own (an AnalyserNode fed several
    // channels would down-mix them first: -6 dB for a hard-panned stereo
    // sound, and only the front left of 7.1 / 7.1.4). `skip` = a channel left
    // out of the power sum (the LFE on the master).
    const meterFor = (name, src, chans, skip) => {
      const sp = named(ctx.createChannelSplitter(chans), name, "splitter");
      link(src, sp);
      const ans = [];
      for (let c = 0; c < chans; c++) {
        const an = named(ctx.createAnalyser(), name + "_" + c, "analyser"); an.fftSize = 1024;
        link(sp, an, c); ans.push(an);
      }
      return { split: sp, ans, skip: skip === undefined ? -1 : skip };
    };

    // ---- the master and the limiter ----
    E.master = gainN("master", N, "discrete");
    E.masterFader = gainN("master_fader");
    E.masterAuto = gainN("master_auto");
    link(E.master, E.masterFader); link(E.masterFader, E.masterAuto);
    E.ceilingDb = -1;
    E.clipPre = gainN("ceiling_pre");
    E.clip = named(ctx.createWaveShaper(), "ceiling_clip", "waveshaper");
    E.clip.oversample = "none";
    const CLIP_H = 4;
    E.clipPre.gain.value = 1 / CLIP_H;
    // The limiters work from LIM_DB under the ceiling; the clipper's knee
    // starts CLIP_KNEE_DB under it, above anything a limiter lets through
    // when it keeps up, so the clipper only rounds the overshoot of a fast
    // transient instead of shaping everything near full scale.
    const LIM_DB = 1.0, CLIP_KNEE_DB = 0.3;
    function clipCurve(ceilDb) {
      // y = x up to the knee, then a tanh knee that approaches the ceiling and
      // never passes it; odd length so 0 maps exactly to 0
      const n = 16385, c = new Float32Array(n), cl = dbToGain(ceilDb), k = cl * dbToGain(-CLIP_KNEE_DB);
      for (let i = 0; i < n; i++) {
        const a = CLIP_H * (2 * i / (n - 1) - 1), m = Math.abs(a);
        c[i] = m <= k ? a : Math.sign(a) * (k + (cl - k) * Math.tanh((m - k) / (cl - k)));
      }
      c[(n - 1) / 2] = 0;
      return c;
    }
    E.clip.curve = clipCurve(E.ceilingDb);
    // A limiter is two DynamicsCompressors (20:1, hard knee, fastest attack)
    // in series, each followed by a gain that cancels the node's automatic
    // make-up. One stage holds a steady signal to within 1 dB of its
    // threshold but lets a gunshot's first millisecond through (a +12 dB
    // burst comes out ~3 dB over the threshold); the second stage catches
    // that. Each stage adds the 6 ms look-ahead. `mono` = a 1-channel limiter.
    const limiters = [];
    const limiterFor = (name, mono) => {
      const stage = (cname, mname) => {
        const c = named(ctx.createDynamicsCompressor(), cname, "compressor");
        c.knee.value = 0; c.ratio.value = 20; c.attack.value = 0; c.release.value = 0.12;
        if (mono) { c.channelCount = 1; c.channelCountMode = "explicit"; }
        const mk = gainN(mname);
        link(c, mk);
        return { c, mk };
      };
      const a = stage(name, name + "_makeup_1"), b = stage(name + "_2", name + "_makeup");
      link(a.mk, b.c);
      const L = { c: a.c, mk: b.mk, stages: [a, b] };
      limiters.push(L);
      return L;
    };
    function setLimiter(ceilDb) {
      const T = ceilDb - LIM_DB;
      for (const L of limiters) for (const st of L.stages) {
        st.c.threshold.value = T;
        st.mk.gain.value = dbToGain(-autoMakeupDb(T, 20, 0));
      }
    }
    // the gain reduction a limiter is applying now (both stages, dB <= 0)
    const limiterGr = (L) => L.stages.reduce((sum, st) => sum + (st.c.reduction || 0), 0);
    const main = limiterFor("limiter");
    E.limiter = main.c;
    if (N > 2) {
      E.masterSplit = named(ctx.createChannelSplitter(N), "master_split", "splitter");
      link(E.masterAuto, E.masterSplit);
      E.merger = named(ctx.createChannelMerger(N), N === 6 ? "merger_5_1" : N === 8 ? "merger_7_1" : "merger_7_1_4", "merger");
      for (const pr of PAIRS) {
        if (pr.length === 2) {
          const L = pr[0] === 0 ? main : limiterFor("limiter_" + pr[0] + "_" + pr[1]);
          const m2 = named(ctx.createChannelMerger(2), "limiter_in_" + pr[0], "merger");
          link(E.masterSplit, m2, pr[0], 0); link(E.masterSplit, m2, pr[1], 1);
          link(m2, L.c);
          const sp = named(ctx.createChannelSplitter(2), pr[0] === 0 ? "mains_split" : "limiter_split_" + pr[0], "splitter");
          link(L.mk, sp);
          link(sp, E.merger, 0, pr[0]); link(sp, E.merger, 1, pr[1]);
          if (pr[0] === 0) E.split = sp;
        } else {
          const L = limiterFor("limiter_c", true);
          link(E.masterSplit, L.c, pr[0]);
          link(L.mk, E.merger, 0, pr[0]);
        }
      }
      link(E.merger, E.clipPre);
    } else {
      link(E.masterAuto, E.limiter);
      link(main.mk, E.clipPre);
    }
    link(E.clipPre, E.clip);
    link(E.clip, dest);
    setLimiter(E.ceilingDb);
    E.setCeiling = function (db) {
      E.ceilingDb = clampf(+db || -1, -12, 0);
      if (!E.clipBypassed) E.clip.curve = clipCurve(E.ceilingDb);
      setLimiter(E.ceilingDb);
    };
    // Test hook: the clipper becomes a straight wire, so a render shows what
    // the limiters alone let through (gate 25 asserts it per channel).
    E.setClipBypass = function (on) {
      E.clipBypassed = !!on;
      E.clipPre.gain.value = on ? 1 : 1 / CLIP_H;
      E.clip.curve = on ? null : clipCurve(E.ceilingDb);
    };

    // ---- LFE bus: fader, mute, the master's level, alignment, 25-80 Hz ----
    E.lfe = gainN("lfe", 1, "speakers");
    E.lfeFader = gainN("lfe_fader"); E.lfeMute = gainN("lfe_mute"); E.lfeMaster = gainN("lfe_master");
    E.lfeAlign = named(ctx.createDelay(0.1), "lfe_align", "delay");
    // the mains pass a bus compressor and then a limiter; the LFE passes this
    // delay (for the bus compressor) and then a limiter of its own (N-channel
    // modes) or the mains limiter (stereo, folded in)
    E.lfeAlign.delayTime.value = BUS_LAT;
    // a 25 Hz Butterworth high-pass and two 80 Hz Butterworth low-passes in
    // series (a 4th-order Linkwitz-Riley: -6 dB at 80 Hz, no bump below)
    E.lfeHigh = biq("lfe_highpass", "highpass", 25, Math.SQRT1_2);
    E.lfeLow = biq("lfe_lowpass_a", "lowpass", 80, Math.SQRT1_2);
    E.lfeLow2 = biq("lfe_lowpass_b", "lowpass", 80, Math.SQRT1_2);
    link(E.lfe, E.lfeFader); link(E.lfeFader, E.lfeMute); link(E.lfeMute, E.lfeMaster); link(E.lfeMaster, E.lfeAlign);
    link(E.lfeAlign, E.lfeHigh); link(E.lfeHigh, E.lfeLow); link(E.lfeLow, E.lfeLow2);
    if (N > 2) {
      // the LFE channel gets its own limiter: it carries the loudest low end
      // in the mix and the pair limiters never see it
      const L = limiterFor("lfe_limiter", true);
      link(E.lfeLow2, L.c);
      link(L.mk, E.merger, 0, LAY.lfe);
      E.lfeLimiter = L.c;
      setLimiter(E.ceilingDb);
    } else link(E.lfeLow2, E.limiter);                  // folded into the mains

    // ---- convolution rooms 0.4 / 1.2 / 3.0 s and the outdoor echo ----
    E.reverbReturn = gainN("reverb_return", 2, "speakers");
    E.rooms = [0.4, 1.2, 3.0].map((rt, i) => {
      const cv = named(ctx.createConvolver(), "room_" + rt.toFixed(1) + "s", "convolver");
      cv.normalize = true;
      cv.buffer = makeImpulse(ctx, rt, 0xA11CE + i);
      const send = gainN("room_send_" + i);
      link(send, cv); link(cv, E.reverbReturn);
      return { rt, cv, send };
    });
    // Outdoors: sparse discrete echoes off distant facades, high frequencies
    // lost per bounce. The last facade's echo comes round a second time
    // (x 0.32) through every facade again. That second pass is written out as
    // taps of its own instead of a feedback loop: a loop is a cycle in the
    // graph, and the browser breaks a cycle by letting one node in it lag a
    // render quantum; which node depends on the order the graph is walked, so
    // the loop's echoes moved by 128 samples from one render to the next.
    E.echo = { in: gainN("echo_send"), taps: [] };
    {
      const sum = gainN("echo_sum");
      const T = [[0.113, -0.6, 0.55], [0.187, 0.5, 0.45], [0.291, -0.25, 0.38], [0.433, 0.7, 0.3]];
      const lpHz = (i) => 2600 - 350 * i;
      const tap = (name, d, hz, g, pan) => {
        const dl = named(ctx.createDelay(1.0), name, "delay"); dl.delayTime.value = d;
        const lp = biq(name + "_lp", "lowpass", hz[0], 0.6);
        let last = lp;
        link(E.echo.in, dl); link(dl, lp);
        if (hz[1]) { const lp2 = biq(name + "_lp2", "lowpass", hz[1], 0.6); link(lp, lp2); last = lp2; }
        const gg = gainN(name + "_gain"); gg.gain.value = g;
        const pn = named(ctx.createStereoPanner(), name + "_pan", "panner"); pn.pan.value = pan;
        link(last, gg); link(gg, pn); link(pn, sum);
        E.echo.taps.push(dl);
      };
      T.forEach(([d, pan, g], i) => tap("echo_tap_" + i, d, [lpHz(i)], g, pan));
      const [d3, , g3] = T[3], again = 0.32;
      T.forEach(([d, pan, g], i) => tap("echo_tap_" + i + "_again", d3 + d, [lpHz(3), lpHz(i)], g3 * again * g, pan));
      link(sum, E.reverbReturn);
    }

    // ---- channel strips ----
    E.bus = Object.create(null);
    function makeStrip(def) {
      const id = def.id, S = { id, def, auto: false, dryOn: true, fxOn: true, faderDb: def.flat, autoGainDb: 0, comps: [], pans: [] };
      if (def.kind === "lfe") {
        Object.assign(S, { in: E.lfe, fader: E.lfeFader, mute: E.lfeMute, out: E.lfeLow2 });
        S.meter = meterFor("lfe_meter", E.lfeLow2, 1);
        E.bus[id] = S; return S;
      }
      const wide = def.kind === "object" ? N : 2;
      if (def.kind === "return") S.in = E.reverbReturn;
      else S.in = gainN(def.node, wide, def.kind === "object" ? "discrete" : "speakers");
      if (def.kind === "object") { S.in2 = gainN(id + "_center", 2, "speakers"); link(S.in2, S.in); }
      S.duck = gainN(id + "_duck");
      S.eqLow = biq(id + "_eq_low", "lowshelf", 120, 0.707, 0);
      S.eqMid = biq(id + "_eq_mid", "peaking", 1000, 0.9, 0);
      S.eqHigh = biq(id + "_eq_high", "highshelf", 8000, 0.707, 0);
      S.autoEq = biq(id + "_auto_eq", "peaking", AUTO_RULES.carve.hz, AUTO_RULES.carve.q, 0);
      S.autoHi = biq(id + "_auto_hi", "peaking", AUTO_RULES.harsh.hz, AUTO_RULES.harsh.q, 0);
      link(S.in, S.eqLow); link(S.eqLow, S.eqMid); link(S.eqMid, S.eqHigh); link(S.eqHigh, S.autoEq); link(S.autoEq, S.autoHi);
      S.makeup = gainN(id + "_makeup");
      if (wide === 2) {
        const c = comp(id + "_comp"), p = named(ctx.createStereoPanner(), id + "_pan", "panner");
        link(S.autoHi, c); link(c, p); link(p, S.makeup);
        S.comps.push(c); S.pans.push(p);
      } else {
        const sp = named(ctx.createChannelSplitter(N), id + "_split", "splitter");
        const mg = named(ctx.createChannelMerger(N), id + "_merge", "merger");
        link(S.autoHi, sp);
        for (const pr of PAIRS) {
          const c = comp(id + "_comp_" + pr[0]);
          if (pr.length === 2) {
            const m2 = named(ctx.createChannelMerger(2), id + "_pair_" + pr[0], "merger");
            link(sp, m2, pr[0], 0); link(sp, m2, pr[1], 1);
            const p = named(ctx.createStereoPanner(), id + "_pan_" + pr[0], "panner");
            const s2 = named(ctx.createChannelSplitter(2), id + "_unpair_" + pr[0], "splitter");
            link(m2, c); link(c, p); link(p, s2); link(s2, mg, 0, pr[0]); link(s2, mg, 1, pr[1]);
            S.pans.push(p);
          } else {
            c.channelCount = 1; c.channelCountMode = "explicit";
            link(sp, c, pr[0]); link(c, mg, 0, pr[0]);
          }
          S.comps.push(c);
        }
        link(mg, S.makeup);
      }
      S.autoGain = gainN(id + "_auto_gain");
      S.fader = gainN(id + "_fader");
      S.mute = gainN(id + "_mute");
      // the duck sits after the compressor, so the compressor cannot push back against it
      link(S.makeup, S.duck); link(S.duck, S.autoGain); link(S.autoGain, S.fader); link(S.fader, S.mute);
      S.out = S.mute;
      link(S.mute, E.master);
      if (def.kind === "return" && N > 2) {
        // the reverb also wraps around: L/R copies into the surrounds at -3 dB
        const sp = named(ctx.createChannelSplitter(2), "reverb_wrap_split", "splitter");
        const mg = named(ctx.createChannelMerger(N), "reverb_wrap", "merger");
        const g = gainN("reverb_wrap_gain"); g.gain.value = 0.708;
        link(S.mute, sp);
        const sur = LAY.speakers.filter((s) => s.el === 0 && Math.abs(s.az) > 60);
        for (const s of sur) link(sp, mg, s.az < 0 ? 0 : 1, s.ch);
        link(mg, g); link(g, E.master);
      }
      S.meter = meterFor(id + "_meter", S.mute, wide);
      if (def.kind !== "return") {
        S.send = gainN(id + "_send"); S.send.gain.value = 0;
        link(S.mute, S.send); link(S.send, E.rooms[1].send);
      }
      if (def.kind === "object" || id === "music") {
        // the sends and the LFE of this bus's voices follow its level, mute and
        // ducking: rooms 0-2, the outdoor echo and the LFE as one 5-channel
        // signal through two mirror gains
        S.fx = named(ctx.createChannelMerger(5), id + "_fx", "merger");
        S.fxDuck = gainN(id + "_fx_duck", 5, "discrete");
        S.fxLevel = gainN(id + "_fx_level", 5, "discrete");
        S.fxSplit = named(ctx.createChannelSplitter(5), id + "_fx_split", "splitter");
        link(S.fx, S.fxDuck); link(S.fxDuck, S.fxLevel); link(S.fxLevel, S.fxSplit);
        for (let i = 0; i < 3; i++) link(S.fxSplit, E.rooms[i].send, i);
        link(S.fxSplit, E.echo.in, 3);
        link(S.fxSplit, E.lfe, 4);
      }
      E.bus[id] = S;
      return S;
    }
    for (const d of BUS_DEFS) makeStrip(d);
    // A silent source that never ends holds every shared input active. The
    // browser switches a node off, on its own schedule, once everything feeding
    // it has gone quiet. With this the shared graph runs every quantum and its
    // output depends only on what was scheduled.
    {
      const ka = E.keepAlive = ctx.createConstantSource();
      ka.offset.value = 0;
      const ins = [E.master, E.lfe, E.reverbReturn, E.echo.in];
      for (const r of E.rooms) ins.push(r.send);
      for (const id of BUS_IDS) { const S = E.bus[id]; if (S.in && ins.indexOf(S.in) < 0) ins.push(S.in); if (S.in2) ins.push(S.in2); }
      for (const n of ins) ka.connect(n);
      for (const id of BUS_IDS) if (E.bus[id].fx) for (let i = 0; i < 5; i++) ka.connect(E.bus[id].fx, 0, i);
      ka.start(0);
    }
    E.sfx = E.bus.sfx.in; E.ambient = E.bus.ambient.in; E.music = E.bus.music.in;
    E.weapons = E.bus.weapons.in; E.voiceBus = E.bus.voice.in; E.ui = E.bus.ui.in;
    E.baseGain = { music: 1, ambient: 1 };

    // ---- loudness taps: K-weighted, per channel (the LFE is not measured) ----
    // E.loud reads what leaves the limiter (the meter the player sees);
    // E.loudProg reads the program before the master fader and the loudness
    // rider, so the rider never hears its own gain or the player's volume.
    // read() = the weighted mean square of the samples rendered since the
    // previous call ({ms, frames}; frames = 0 on the first call). The
    // analysers hold 8192 samples (~170 ms), so a caller reads at least
    // every ~150 ms.
    const loudTaps = (prefix, src) => {
      const kw = kWeighting(ctx.sampleRate);
      const sp = named(ctx.createChannelSplitter(N), prefix ? "loudness_" + prefix + "_split" : "loudness_split", "splitter");
      link(src, sp);
      const T = { taps: [], last: -1, buf: new Float32Array(8192) };
      const chans = N === 2 ? [{ ch: 0, az: -30, el: 0 }, { ch: 1, az: 30, el: 0 }] : LAY.speakers;
      const nm = (k, ch) => "kweight_" + (prefix ? prefix + "_" : "") + k + "_" + ch;
      for (const s of chans) {
        const f1 = named(ctx.createIIRFilter(kw.shelf.b, kw.shelf.a), nm("shelf", s.ch), "iir");
        const f2 = named(ctx.createIIRFilter(kw.hp.b, kw.hp.a), nm("hp", s.ch), "iir");
        const an = named(ctx.createAnalyser(), (prefix ? "loudness_" + prefix + "_" : "loudness_") + s.ch, "analyser"); an.fftSize = 8192;
        link(sp, f1, s.ch); link(f1, f2); link(f2, an);
        T.taps.push({ an, w: bs1770Weight(s.az, s.el), ch: s.ch });
      }
      T.read = function () {
        const now = ctx.currentTime;
        if (T.last < 0) { T.last = now; return { ms: 0, frames: 0 }; }
        const frames = Math.max(0, Math.round((now - T.last) * ctx.sampleRate));
        T.last = now;
        if (!frames) return { ms: 0, frames: 0 };
        const n = Math.min(frames, 8192);
        let ms = 0;
        for (const t of T.taps) {
          t.an.getFloatTimeDomainData(T.buf);
          let s = 0;
          for (let i = 8192 - n; i < 8192; i++) s += T.buf[i] * T.buf[i];
          ms += t.w * s / n;
        }
        return { ms, frames };
      };
      return T;
    };
    E.loud = loudTaps("", E.clip);
    E.loudProg = loudTaps("prog", E.master);

    // ---- noise, shock, curves ----
    E.noise = makeNoise(ctx, 2.0, 0xBEEF, false);
    E.pink = makeNoise(ctx, 4.0, 0xC0FFEE, true);
    E.nwave = makeNWave(ctx);
    E.softClip = softClipCurve(2.2);
    E.panning = E.renderer === "hrtf" ? "HRTF" : E.renderer === "none" ? "none" : "equalpower";

    // ---- automatic-mix lanes ----
    // A lane is a small model whose value(t) the mixer's readouts show. A
    // change is written to the lane's AudioParams as a handful of native
    // automation events from that moment on, so the browser plays exactly the
    // model, the cost does not grow with the length of a firefight, and an
    // offline render of the same calls schedules the same events.
    //
    // Duck lane: each duck is a trapezoid in dB (attack, hold, release) and
    // the lane follows the deepest of them, their lower envelope. That is
    // piecewise linear in dB; its corners are found exactly and written as
    // exponential ramps (a straight line in dB is an exponential in gain).
    const trapDb = (e, t) => {
      const u = t - e.t;
      if (u <= 0 || u >= e.a + e.h + e.r) return 0;
      if (u < e.a) return e.db * u / e.a;
      if (u <= e.a + e.h) return e.db;
      return e.db * (1 - (u - e.a - e.h) / e.r);
    };
    // the slope just right of t (side +1) or just left of it (side -1)
    const trapSlope = (e, t, side) => {
      const u = t - e.t, end = e.a + e.h + e.r;
      if (side > 0 ? (u < 0 || u >= end) : (u <= 0 || u > end)) return 0;
      if (side > 0 ? u < e.a : u <= e.a) return e.db / e.a;
      if (side > 0 ? u < e.a + e.h : u <= e.a + e.h) return 0;
      return -e.db / e.r;
    };
    function makeDuckLane(params) {
      const L = { kind: "duck", params, events: [], pushes: 0 };
      const env = (t) => { let m = 0; for (const e of L.events) { const v = trapDb(e, t); if (v < m) m = v; } return m; };
      L.db = env;
      L.value = (t) => dbToGain(env(t));
      // the deepest line at t seen from the right (+1) or the left (-1)
      const line = (t, side) => {
        let v = 0, sl = 0;
        for (const e of L.events) {
          const x = trapDb(e, t), k = trapSlope(e, t, side);
          if (x < v - 1e-9) { v = x; sl = k; } else if (x <= v + 1e-9 && (side > 0 ? k < sl : k > sl)) sl = k;
        }
        return [v, sl];
      };
      // corners of the lower envelope after `from`: every trapezoid corner,
      // and inside each gap the points where the deepest line changes (the
      // envelope is the minimum of straight lines there: concave, so the two
      // end tangents meet at a corner of it)
      function corners(from) {
        const ts = [from];
        for (const e of L.events) for (const c of [e.t, e.t + e.a, e.t + e.a + e.h, e.t + e.a + e.h + e.r]) if (c > from) ts.push(c);
        ts.sort((a, b) => a - b);
        const out = [];
        const split = (ta, tb, depth) => {
          const [va, sa] = line(ta, 1), [vb, sb] = line(tb, -1);
          if (depth > 24 || sa === sb || Math.abs(va + sa * (tb - ta) - vb) < 1e-7) return;
          const tx = (vb - va + sa * ta - sb * tb) / (sa - sb);
          if (!(tx > ta + 1e-6 && tx < tb - 1e-6)) return;
          split(ta, tx, depth + 1); out.push(tx); split(tx, tb, depth + 1);
        };
        let prev = -Infinity;
        for (const t of ts) {
          if (t - prev < 1e-6) continue;
          if (prev > -Infinity) split(prev, t, 0);
          out.push(t); prev = t;
        }
        return out;
      }
      L.push = (ev) => {
        const now = ctx.currentTime, from = Math.max(ev.t, now);
        L.events = L.events.filter((e) => e.t + e.a + e.h + e.r > now);
        const held = env(from);                       // what the params are doing at `from`
        // A duck of the same shape within 50 ms of the latest one and no
        // deeper than it (by up to 6 dB shallower) counts as part of it: it
        // extends that duck's hold at the deeper level. Sustained fire then
        // keeps a few events instead of hundreds; a deeper duck is always an
        // event of its own, so nothing already scheduled changes depth.
        let m = null;
        for (const e of L.events) if (e.a === ev.a && e.r === ev.r && e.h0 === ev.h && ev.t >= e.tLast && ev.t - e.tLast <= Math.min(0.05, ev.h) &&
                                      ev.db >= e.db - 1e-9 && ev.db - e.db <= 6) m = e;
        if (m) { m.h = ev.t + m.h0 - m.t; m.tLast = ev.t; }
        else L.events.push({ t: ev.t, db: ev.db, a: ev.a, h: ev.h, r: ev.r, h0: ev.h, tLast: ev.t });
        if (L.events.length > 48) L.events.splice(0, L.events.length - 48);
        // the corners after `from`, without those where the envelope runs
        // straight through (a hidden duck's corners)
        const pts = [];
        for (const t of corners(from)) if (t > from) pts.push([t, env(t)]);
        const keep = [];
        let pt = from, pv = held;
        for (let i = 0; i < pts.length; i++) {
          const [t, v] = pts[i];
          if (i + 1 < pts.length) {
            const s1 = (v - pv) / (t - pt), s2 = (pts[i + 1][1] - v) / (pts[i + 1][0] - t);
            if (Math.abs(s1 - s2) <= 1e-6 * (1 + Math.abs(s1) + Math.abs(s2))) continue;
          }
          keep.push(pts[i]); pt = t; pv = v;
        }
        for (const p of L.params) {
          // drop what was scheduled from `from` on, rebuild the segment that
          // crosses it (an exponential ramp to its own value at `from` lies on
          // the same curve), then the new corners
          p.cancelScheduledValues(from);
          p.exponentialRampToValueAtTime(dbToGain(held), from);
          for (const [t, v] of keep) p.exponentialRampToValueAtTime(dbToGain(v), t);
        }
        L.pushes++;
      };
      L.reset = () => {
        L.events.length = 0;
        const now = ctx.currentTime;
        for (const p of L.params) { p.cancelScheduledValues(now); p.setValueAtTime(1, now); }
      };
      return L;
    }
    // Density lane (adaptive EQ): every onset adds its weight w to a running
    // density A that decays with tauRelease; the lane's target is the
    // saturating carve maxDb * (1 - e^(-A/k)). The param chases that target
    // with tauAttack, and 3 tauAttack after the last onset it starts back to
    // 0 dB with tauRelease. Each segment is a native setTargetAtTime, so the
    // model below is the param, sample for sample.
    function makeDensityLane(params, rule, maxDb) {
      const L = { kind: "density", params, rule, maxDb, segs: [], A: 0, tA: -Infinity, pushes: 0 };
      const segVal = (g, t) => {
        if (t < g.tr) return g.c + (g.v0 - g.c) * Math.exp(-(t - g.t0) / rule.tauAttack);
        const vr = g.c + (g.v0 - g.c) * Math.exp(-(g.tr - g.t0) / rule.tauAttack);
        return vr * Math.exp(-(t - g.tr) / rule.tauRelease);
      };
      L.value = (t) => { for (let i = L.segs.length - 1; i >= 0; i--) if (t >= L.segs[i].t0) return segVal(L.segs[i], t); return 0; };
      L.push = (t, w) => {
        const now = ctx.currentTime;
        t = Math.max(t, now, L.tA);                    // an onset older than the last one joins it
        L.A = (L.tA > -Infinity ? L.A * Math.exp(-(t - L.tA) / rule.tauRelease) : 0) + w;
        L.tA = t;
        const v = L.value(t), c = maxDb * (1 - Math.exp(-L.A / rule.k));
        const g = { t0: t, v0: v, c, tr: t + 3 * rule.tauAttack };
        const last = L.segs[L.segs.length - 1];
        if (last && last.t0 === t) { g.v0 = last.v0; L.segs[L.segs.length - 1] = g; } else L.segs.push(g);
        if (L.segs.length > 8) L.segs.shift();
        for (const p of L.params) {
          p.cancelScheduledValues(t);
          p.setValueAtTime(g.v0, t);
          p.setTargetAtTime(c, t, rule.tauAttack);
          p.setTargetAtTime(0, g.tr, rule.tauRelease);
        }
        L.pushes++;
      };
      L.reset = () => {
        L.segs.length = 0; L.A = 0; L.tA = -Infinity;
        const now = ctx.currentTime;
        for (const p of L.params) { p.cancelScheduledValues(now); p.setValueAtTime(0, now); }
      };
      return L;
    }
    for (const id of BUS_IDS) {
      const S = E.bus[id];
      if (!S.duck) continue;
      S.duckLane = makeDuckLane(S.fxDuck ? [S.duck.gain, S.fxDuck.gain] : [S.duck.gain]);
      const carve = AUTO_RULES.carve[id] || 0, harsh = AUTO_RULES.harsh[id] || 0;
      S.eqLane = makeDensityLane([S.autoEq.gain], AUTO_RULES.carve, carve);
      S.hiLane = makeDensityLane([S.autoHi.gain], AUTO_RULES.harsh, harsh);
    }
    E.mix = { automix: false, ceilingDb: -1, lastResolved: null };
    const laneOk = (id) => E.mix.automix && E.bus[id] && E.bus[id].auto && E.bus[id].duckLane;
    function autoDuck(id, t, db, a, h, r) {
      if (!laneOk(id) || !(db < 0)) return false;
      E.bus[id].duckLane.push({ t, db, a, h, r });
      return true;
    }
    function autoDensity(id, lane, t, w) {
      if (!laneOk(id) || !(E.bus[id][lane].maxDb < 0) || !(w > 0)) return false;
      E.bus[id][lane].push(t, w);
      return true;
    }
    // How audible a voice is, 0..1, from its peak level at the listener
    // (`lvl`, 1 = full scale): 0 at -40 dB and below, 1 at 0 dB.
    const audibility = (lvl) => (lvl > 0 ? clampf((20 * Math.log10(lvl) + 40) / 40, 0, 1) : 0);
    // What a voice of `kind` on `bus` heard from t at peak level `lvl` does to
    // the mix. A voice you can barely hear (audibility under 0.1, i.e. under
    // -36 dBFS: a far or fully occluded shot) changes nothing; brass changes
    // nothing; louder shots duck deeper (the whole depth scales with
    // audibility).
    function autoOnVoice(bus, t, lvl, dur, kind) {
      if (!E.mix.automix) return;
      const src = E.bus[bus];
      if (!src || !src.dryOn || src.faderDb === -Infinity) return;      // a bus you cannot hear ducks nothing
      const R = AUTO_RULES, k = audibility(lvl);
      if (k < R.audible) return;
      if (bus === "weapons") {
        if (kind === SOUND.Casing) return;
        const W = R.weaponDuck;
        let any = autoDuck("music", t, (W.music[0] + W.music[1] * k) * k, W.attack, W.hold, W.release);
        any = autoDuck("ambient", t, (W.ambient[0] + W.ambient[1] * k) * k, W.attack, W.hold, W.release) || any;
        any = autoDensity("music", "eqLane", t, k) || any;
        any = autoDensity("ambient", "eqLane", t, k) || any;
        any = autoDensity("weapons", "hiLane", t, k) || any;
        if (any) {
          E.auto.weaponOnsets.push(t);
          if (E.auto.weaponOnsets.length > 256) E.auto.weaponOnsets.shift();
        }
      } else if (bus === "voice") {
        const V = R.voiceDuck, h = Math.max(0.1, dur || 0.9);
        autoDuck("music", t, V.music, V.attack, h, V.release);
        autoDuck("ambient", t, V.ambient, V.attack, h, V.release);
        autoDuck("weapons", t, V.weapons, V.attack, h, V.release);
      }
    }
    E.auto = { rules: AUTO_RULES, weaponOnsets: [], onVoice: autoOnVoice };

    // ---- the object renderer ----
    // Listener frame: right = (-cos yaw, 0, sin yaw), forward = (sin yaw, 0,
    // cos yaw), up = +Y (right-handed, +Y up, a larger yaw turns left). Web
    // Audio's listener faces -Z with +X on its right, so a source at
    // (right, up, forward) sits at (right, up, -forward).
    function rel(pos) {
      const L = E.listener, dx = pos[0] - L.pos[0], dy = pos[1] - L.pos[1], dz = pos[2] - L.pos[2];
      const cy = Math.cos(L.yaw), sy = Math.sin(L.yaw);
      const right = -dx * cy + dz * sy, fwd = dx * sy + dz * cy;
      const d = Math.hypot(right, dy, fwd);
      return { right, up: dy, fwd, d, az: Math.atan2(right, fwd) * 180 / Math.PI, el: Math.atan2(dy, Math.hypot(right, fwd)) * 180 / Math.PI };
    }
    E.rel = rel;
    function speakerGains(r, spread) {
      const gE = vbapRing(ear, r.az), g = new Float64Array(N);
      let wt = 0;
      if (top.length && r.el > 0) wt = clampf(r.el / 45, 0, 1);
      const ce = Math.cos(wt * Math.PI / 2), st = Math.sin(wt * Math.PI / 2);
      ear.forEach((s, i) => { g[s.ch] += gE[i] * ce; });
      if (wt > 0) { const gT = vbapRing(top, r.az); top.forEach((s, i) => { g[s.ch] += gT[i] * st; }); }
      if (spread > 0) {
        // a source at the listener's head (her own gun) is not a point: blend
        // toward an even spread over the ear ring, keeping total power
        const u = 1 / Math.sqrt(ear.length);
        for (const s of ear) g[s.ch] = (1 - spread) * g[s.ch] + spread * u;
        let p = 0; for (let c = 0; c < N; c++) p += g[c] * g[c];
        const k = 1 / Math.sqrt(p || 1); for (let c = 0; c < N; c++) g[c] *= k;
      }
      return g;
    }
    function placePanner(pn, r, now) {
      const n = r.d > 1e-6 ? r.d : 1;
      const x = r.d > 1e-6 ? r.right / n : 0, y = r.d > 1e-6 ? r.up / n : 0, z = r.d > 1e-6 ? -r.fwd / n : -1;
      if (pn.positionX) {
        if (now > 0) { pn.positionX.setTargetAtTime(x, now, 0.02); pn.positionY.setTargetAtTime(y, now, 0.02); pn.positionZ.setTargetAtTime(z, now, 0.02); }
        else { pn.positionX.value = x; pn.positionY.value = y; pn.positionZ.value = z; }
      } else pn.setPosition(x, y, z);
    }
    // Connects a mono node to `busId` as an object at `pos`; returns the object.
    function renderObject(src, busId, pos, o) {
      o = o || {};
      const S = E.bus[busId];
      if (!pos || E.renderer === "none") { src.connect(S.in2); return null; }
      const now = ctx.currentTime, end = (o.end || now + 2);
      E.objects = E.objects.filter((ob) => ob.end > now);
      E.hrtfLive = E.objects.filter((ob) => ob.hrtf).length;
      const r = rel(pos);
      const ob = { pos: pos.slice(0, 3), end, bus: busId, spread: o.spread || 0, hrtf: false };
      if (E.renderer === "vbap") {
        const g = speakerGains(r, ob.spread);
        const m = ctx.createChannelMerger(N);
        ob.gains = [];
        for (const s of LAY.speakers) {
          const gg = ctx.createGain(); gg.gain.value = g[s.ch];
          src.connect(gg); gg.connect(m, 0, s.ch);
          ob.gains.push([s.ch, gg]);
        }
        m.connect(S.in);
      } else {
        const pn = ctx.createPanner();
        ob.hrtf = E.renderer === "hrtf" && !o.cheap && E.hrtfLive < AUTO_RULES.hrtfBudget;
        pn.panningModel = ob.hrtf ? "HRTF" : "equalpower";
        pn.distanceModel = "inverse"; pn.refDistance = 1e6; pn.maxDistance = 1e7; pn.rolloffFactor = 1;
        placePanner(pn, r, 0);
        src.connect(pn); pn.connect(S.in);
        ob.pn = pn;
      }
      if (E.objects.length < AUTO_RULES.maxObjects) E.objects.push(ob);
      return ob;
    }
    // The listener moved: every object still sounding is re-panned.
    E.setListener = function (pos, yaw) {
      E.listener.pos = pos.slice(0, 3); E.listener.yaw = yaw || 0;
      const now = ctx.currentTime;
      if (now <= 0 || !E.objects.length) return;
      E.objects = E.objects.filter((ob) => ob.end > now);
      for (const ob of E.objects) {
        const r = rel(ob.pos);
        if (ob.pn) placePanner(ob.pn, r, now);
        else if (ob.gains) { const g = speakerGains(r, ob.spread); for (const [ch, gg] of ob.gains) gg.gain.setTargetAtTime(g[ch], now, 0.02); }
      }
    };
    E.setWorld = function (w) { E.world = w || null; };

    // ---- primitives ----
    function env(g, t, peak, attack, decay, floor) {
      const p = g.gain;
      p.setValueAtTime(0.0001, t);
      p.linearRampToValueAtTime(peak, t + attack);
      p.exponentialRampToValueAtTime(Math.max(1e-4, floor || 1e-4), t + attack + decay);
    }
    function noiseSrc(t, dur, rate, buf) {
      const s = ctx.createBufferSource();
      s.buffer = buf || E.noise;
      s.playbackRate.value = rate || 1;
      s.loop = true;
      s.loopStart = 0; s.loopEnd = s.buffer.duration;
      s.start(t, (E.rand() * 1.5) % s.buffer.duration);
      s.stop(t + dur + 0.05);
      return s;
    }
    function filt(type, f, q) { const b = ctx.createBiquadFilter(); b.type = type; b.frequency.value = f; b.Q.value = qParam(type, q || Math.SQRT1_2); return b; }
    function osc(type, f, t, dur) { const o = ctx.createOscillator(); o.type = type; o.frequency.setValueAtTime(f, t); o.start(t); o.stop(t + dur + 0.05); return o; }
    function noiseLayer(out, t, o) {
      const s = noiseSrc(t, o.dur, o.rate, o.buf);
      let node = s;
      for (const f of o.filters) { node.connect(f); node = f; }
      const g = ctx.createGain();
      env(g, t, o.peak, o.attack || 0.001, o.dur);
      node.connect(g); g.connect(out);
      return g;
    }
    function toneLayer(out, t, o) {
      const s = osc(o.type || "sine", o.f0, t, o.dur + (o.attack || 0.002));
      if (o.f1) s.frequency.exponentialRampToValueAtTime(Math.max(1, o.f1), t + (o.sweep || o.dur * 0.5));
      const g = ctx.createGain();
      env(g, t, o.peak, o.attack || 0.002, o.dur);
      s.connect(g); g.connect(out);
      return g;
    }
    function subDrop(lfeOut, t, hz, peak, dur) {
      // a sub drop: starts ~1.4x up and falls onto the LFE fundamental
      if (!lfeOut || !(peak > 0) || !(hz > 0)) return;
      toneLayer(lfeOut, t, { f0: hz * 1.4, f1: hz, sweep: 0.06, peak, attack: 0.003, dur });
    }
    function bufferOf(data) {
      const b = ctx.createBuffer(1, Math.max(1, data.length), ctx.sampleRate);
      b.getChannelData(0).set(data);
      return b;
    }
    function playBuf(out, buf, t, gain, rate) {
      const s = ctx.createBufferSource(); s.buffer = buf;
      if (rate && rate !== 1) s.playbackRate.value = rate;
      const g = ctx.createGain(); g.gain.value = gain;
      s.connect(g); g.connect(out); s.start(t);
      return s;
    }
    // kernel cache per profile: 6 blast and 4 action variants
    E.kernels = Object.create(null);
    function kernels(P) {
      let k = E.kernels[P.id];
      if (!k) {
        k = E.kernels[P.id] = { blast: [], mech: [] };
        for (let v = 0; v < 6; v++) k.blast.push(bufferOf(blastKernelData(ctx.sampleRate, P, v)));
        if (P.mech) for (let v = 0; v < 4; v++) k.mech.push(bufferOf(mechKernelData(ctx.sampleRate, P, v)));
      }
      return k;
    }
    E.kernelsFor = (id) => kernels(WEAPONS[id]);

    // ---- the non-gun sound kinds (voice input `out`, LFE input `lfe`) ----
    const SYN = {};
    SYN[SOUND.Explosion] = (out, lfe, t, c) => {
      const lp = filt("lowpass", 3200);
      lp.frequency.setValueAtTime(3200, t);
      lp.frequency.exponentialRampToValueAtTime(180, t + 1.2);
      noiseLayer(out, t, { filters: [lp], peak: 1.0, attack: 0.003, dur: 1.6 });
      for (let i = 0; i < 18; i++) {                                                                                // crackle
        const at = t + 0.05 + 0.8 * E.rand();
        noiseLayer(out, at, { filters: [filt("bandpass", 1500 + 2500 * E.rand(), 2)], peak: 0.15 + 0.15 * E.rand(), dur: 0.02 });
      }
      subDrop(lfe, t, c.lfeHz || 42, 1.0, 1.8);
    };
    SYN[SOUND.Collapse] = (out, lfe, t, c) => {
      noiseLayer(out, t, { filters: [filt("highpass", 1500)], peak: 0.9, attack: 0.0008, dur: 0.05 });              // the member snaps
      noiseLayer(out, t, { filters: [filt("lowpass", 260)], peak: 1.0, attack: 0.04, dur: 2.2, buf: E.pink, rate: 0.7 });   // rumble
      for (let i = 0; i < 24; i++) {                                                                                // debris
        const at = t + 0.1 + 1.5 * E.rand();
        noiseLayer(out, at, { filters: [filt("bandpass", 900 + 3000 * E.rand(), 1.5)], peak: 0.1 + 0.25 * E.rand(), dur: 0.03 + 0.05 * E.rand() });
      }
      subDrop(lfe, t, c.lfeHz || 45, 1.0, 2.0);
    };
    SYN[SOUND.Execution] = (out, lfe, t, c) => {
      noiseLayer(out, t, { filters: [filt("lowpass", 1100)], peak: 1.0, attack: 0.001, dur: 0.16 });               // body slam
      toneLayer(out, t, { f0: 95, f1: 45, sweep: 0.08, peak: 0.9, dur: 0.25 });
      noiseLayer(out, t + 0.01, { filters: [filt("bandpass", 2300, 2.2)], peak: 0.55, attack: 0.0006, dur: 0.05 }); // crunch
      subDrop(lfe, t, c.lfeHz || 48, 1.0, 0.5);
    };
    SYN[SOUND.Takedown] = (out, lfe, t) => {
      noiseLayer(out, t, { filters: [filt("lowpass", 420)], peak: 0.7, attack: 0.004, dur: 0.12 });
      noiseLayer(out, t + 0.05, { filters: [filt("bandpass", 3000, 0.9)], peak: 0.18, attack: 0.03, dur: 0.25 });  // cloth
    };
    SYN[SOUND.Heartbeat] = (out, lfe, t, c) => {
      toneLayer(out, t, { f0: 70, f1: 50, sweep: 0.08, peak: 0.6, attack: 0.006, dur: 0.11 });                      // lub
      toneLayer(out, t + 0.12, { f0: 62, f1: 45, sweep: 0.07, peak: 0.45, attack: 0.006, dur: 0.09 });              // dub
      if (lfe) {
        const hz = c.lfeHz || 55;
        toneLayer(lfe, t, { f0: hz, peak: 1.0, attack: 0.006, dur: 0.11 });
        toneLayer(lfe, t + 0.12, { f0: hz, peak: 0.75, attack: 0.006, dur: 0.09 });
      }
    };
    SYN[SOUND.Snap] = (out, lfe, t) => {
      const s = ctx.createBufferSource(); s.buffer = E.nwave;
      const g = ctx.createGain(); g.gain.value = 1.0;
      s.connect(g); g.connect(out); s.start(t);
      noiseLayer(out, t, { filters: [filt("highpass", 5000)], peak: 0.4, attack: 0.0003, dur: 0.008 });
    };
    SYN[SOUND.Casing] = (out, lfe, t, c) => {
      const P = WEAPONS[c.weapon] || null;
      const cas = CASINGS[c.casing || (P && P.casing) || "brass556"] || CASINGS.brass556;
      const surf = SURFACES[c.surface !== undefined && SURFACES[c.surface] ? c.surface : 2];
      playBuf(out, bufferOf(casingData(ctx.sampleRate, cas, surf, E.rand)), t, cas.level);
    };
    SYN[SOUND.Radio] = (out, lfe, t) => {
      noiseLayer(out, t, { filters: [filt("highpass", 300), filt("lowpass", 3400)], peak: 0.5, attack: 0.002, dur: 0.012 });  // squelch open
      const s = noiseSrc(t, 0.9);
      const hp = filt("highpass", 320), lp = filt("lowpass", 3300);
      const crackle = ctx.createGain();
      crackle.gain.setValueAtTime(0.0001, t);
      for (let k = 0; k < 60; k++) crackle.gain.setValueAtTime(0.12 + 0.3 * E.rand(), t + 0.012 + k * 0.015);
      crackle.gain.setValueAtTime(0.0001, t + 0.92);
      s.connect(hp); hp.connect(lp); lp.connect(crackle); crackle.connect(out);
      toneLayer(out, t + 0.93, { type: "square", f0: 1000, peak: 0.12, attack: 0.002, dur: 0.06 });               // roger beep
    };
    SYN[SOUND.Rotor] = (out, lfe, t, c) => {
      const dur = 0.56;
      const s = noiseSrc(t, dur, 0.8);
      const lp = filt("lowpass", 420);
      const amp = ctx.createGain();
      amp.gain.setValueAtTime(0.0001, t);
      amp.gain.linearRampToValueAtTime(0.5, t + 0.05);
      amp.gain.setValueAtTime(0.5, t + dur - 0.05);
      amp.gain.linearRampToValueAtTime(0.0001, t + dur);
      const lfo = osc("sawtooth", 18, t, dur);                     // four blades x 4.5 rev/s
      const depth = ctx.createGain(); depth.gain.value = 0.45;
      lfo.connect(depth); depth.connect(amp.gain);
      s.connect(lp); lp.connect(amp); amp.connect(out);
      const tail = osc("sawtooth", 96, t, dur);                     // tail rotor buzz
      const bp = filt("bandpass", 96 * 4, 3);
      const tg = ctx.createGain();
      tg.gain.setValueAtTime(0.0001, t); tg.gain.linearRampToValueAtTime(0.06, t + 0.05);
      tg.gain.setValueAtTime(0.06, t + dur - 0.05); tg.gain.linearRampToValueAtTime(0.0001, t + dur);
      tail.connect(bp); bp.connect(tg); tg.connect(out);
      if (lfe) toneLayer(lfe, t, { f0: c.lfeHz || 40, peak: 0.5, attack: 0.05, dur });
    };
    const VOICE_LEN = { 5: 1.7, 6: 2.4, 7: 0.6, 8: 0.4, 9: 0.3, 10: 0.1, 11: 0.5, 12: 1.0, 13: 0.6 };

    // ---- voices ----
    function roomSends(rt60) {
      // log-spaced crossfade between the 0.4 / 1.2 / 3.0 s rooms
      const x = Math.log(clampf(rt60, 0.4, 3.0) / 0.4) / Math.log(3.0);        // 0..1.83 over the two spans
      const w = [0, 0, 0];
      if (x <= 1) { w[0] = 1 - x; w[1] = x; } else { const y = Math.min(1, (x - 1) / (Math.log(2.5) / Math.log(3.0))); w[1] = 1 - y; w[2] = y; }
      return w;
    }
    // Indoors or out: a source with open sky above it (no solid box within 40 m
    // straight up) is outdoors.
    function outdoors(pos) { return !!(E.world && pos && !firstHit(E.world, pos, [0, 1, 0], 40)); }
    // Air absorption (ISO 9613-1, 20 C / 70 % RH) over `metres` as three
    // biquads: a high shelf for the slow loss through the mid band and two
    // low-passes for the steep loss above it, all placed relative to fc, the
    // frequency where the table reaches 5 dB. The constants were fitted to
    // airDb() at 8-400 m: within about 1 dB from 500 Hz to 8 kHz out to 250 m,
    // within 1.2 dB to 6 kHz at 400 m; above that the loss is under-stated
    // where it already exceeds ~25 dB. tools/ci/check_audio.js measures the
    // chain's response band by band. Returns the nodes in series.
    function airChain(metres) {
      const fc = airCutoff(metres, 5);
      const sh = filt("highshelf", fc * 0.34);
      sh.gain.value = -0.57 * airDb(fc * 0.22, metres);
      const lp1 = filt("lowpass", Math.min(fc * 0.95, ctx.sampleRate * 0.49), 0.56);
      const lp2 = filt("lowpass", Math.min(fc * 2.0, ctx.sampleRate * 0.49), 1.07);
      sh.connect(lp1); lp1.connect(lp2);
      return [sh, lp1, lp2];
    }
    E.airChain = airChain;
    // The per-voice chain: gain -> occlusion low-pass -> air absorption ->
    // object renderer -> bus; room / echo sends and the LFE through the bus's
    // followers. Returns {input, lfe, t (arrival), r (geometry)}.
    function voiceChain(c, busId, t, o) {
      const S = E.bus[busId];
      const g = ctx.createGain(); g.gain.value = clampf(c.gain, 0, 1);
      const lp = filt("lowpass", clampf(c.lowpass || K.clearHz, 40, 20000), 0.5);
      g.connect(lp);
      let tail = lp, r = null, arrive = t;
      const geo = c.pos && E.renderer !== "none";
      if (c.pos) {
        r = rel(c.pos);
        if (E.propagation && !c.ducks && !o.noDelay) arrive = t + Math.min(r.d, 1500) / C_SOUND;
        if (r.d > 6) {
          const air = airChain(r.d);
          tail.connect(air[0]); tail = air[air.length - 1];
        }
      }
      const dur = (o.dur || 1) + 0.5;
      const spread = r && r.d < 1.6 ? clampf(1 - r.d / 1.6, 0, 0.6) : 0;
      renderObject(tail, busId, geo ? c.pos : null, { end: arrive + dur, spread, cheap: o.cheap });
      // reverb: the room at the source, more of it relative to the direct
      // sound with distance (diffuse field), the outdoor echo when the source
      // has open sky above it
      const out = outdoors(c.pos);
      const distK = r ? clampf(Math.sqrt(r.d / 3), 1, 3) : 1;
      const w = roomSends(c.rt60 || 0.3);
      const wet = clampf(0.18 + 0.12 * Math.log2(1 + (c.rt60 || 0.3)), 0, 0.6) * distK * (out ? 0.5 : 1);
      if (S.fx) {
        for (let i = 0; i < 3; i++) {
          if (w[i] <= 0) continue;
          const s = ctx.createGain(); s.gain.value = wet * w[i];
          tail.connect(s); s.connect(S.fx, 0, i);
        }
        if (out) { const s = ctx.createGain(); s.gain.value = 0.1 * distK * (o.echo || 1); tail.connect(s); s.connect(S.fx, 0, 3); }
      } else {
        for (let i = 0; i < 3; i++) if (w[i] > 0) { const s = ctx.createGain(); s.gain.value = wet * w[i]; tail.connect(s); s.connect(E.rooms[i].send); }
      }
      let lfeIn = null;
      if (c.lfe > 0) {
        lfeIn = ctx.createGain(); lfeIn.gain.value = clampf(c.lfe, 0, 1);
        if (S.fx) lfeIn.connect(S.fx, 0, 4); else lfeIn.connect(E.lfe);
      }
      return { input: g, lfe: lfeIn, t: arrive, r, outdoors: out, spread };
    }

    // First-order image sources off the ground and the four nearest walls
    // (the acoustic probe's horizontal rays): slapback outdoors, early
    // reflections indoors. [{pos, delay (s after the direct sound), gain, lp}]
    function imageSources(src, lis) {
      const W = E.world;
      if (!W || !src || !lis) return [];
      const direct = Math.max(0.3, dist3(src, lis)), out = [];
      const add = (img, mat, refl) => {
        const path = dist3(img, lis);
        const delay = (path - direct) / C_SOUND;
        if (delay < 0.0008) return;
        const m = MATERIALS[mat] || MATERIALS[2];
        let g = (Math.max(1, direct) / Math.max(1, path)) * Math.sqrt(Math.max(0, 1 - m[4])) * (refl || 1);
        // the image-to-listener segment crosses the reflecting surface itself
        // once by construction; anything more is a blocker
        if (occlusion(W, img, lis).count > 1) return;
        const hfMat = [12000, 7000, 10000, 16000, 6000][mat] || 9000;
        if (g > 0.02) out.push({ pos: img, delay, gain: g, lp: Math.min(hfMat, airCutoff(path, 3)), mat });
      };
      const gh = firstHit(W, src, [0, -1, 0], 6);
      if (gh) { const gy = src[1] - gh.t; add([src[0], 2 * gy - src[1], src[2]], gh.mat, 1); }
      for (let a = 0; a < 4; a++) {
        const d = PROBE_DIRS[a], h = firstHit(W, src, d, 80);
        if (!h || h.t < 0.3) continue;
        const ax = d[0] !== 0 ? 0 : 2, sg = d[0] + d[2];
        const plane = src[ax] + sg * h.t;
        if ((lis[ax] - plane) * (src[ax] - plane) <= 0) continue;          // the listener is behind that wall
        const img = src.slice(0, 3); img[ax] = 2 * plane - src[ax];
        add(img, h.mat, 0.9);
      }
      return out.sort((p, q) => q.gain - p.gain).slice(0, 4);
    }

    // ---- a gunshot ----
    function ampScale(c, P) {
      const kindLevel = SOUNDS[c.kind] ? SOUNDS[c.kind][0] : 1;
      return profileLevel(P) / Math.max(1e-6, kindLevel * (c.scale || 1));
    }
    function playGun(c, t, P) {
      const lis = E.listener.pos;
      const own = c.own !== undefined ? !!c.own : !!(c.pos && dist3(c.pos, lis) < 1.6);
      const amp = ampScale(c, P);
      const V = voiceChain(c, "weapons", t, { dur: (ACTIONS[P.mech] ? ACTIONS[P.mech][ACTIONS[P.mech].length - 1][0] / 1000 : 0) + 0.4, echo: 1.0 });
      const k = kernels(P);
      const vi = Math.floor(E.rand() * k.blast.length) % k.blast.length;
      const rate = 1 + 0.05 * (E.rand() - 0.5);
      const jitter = dbToGain(2 * (E.rand() - 0.5));
      const blastAmp = (P.suppressed ? dbToGain(P.supDb) : 1) * amp * jitter;
      playBuf(V.input, k.blast[vi], V.t, blastAmp, rate);
      if (P.suppressed) {
        // gas leaving the can: a short band-limited hiss, the familiar "thwip"
        noiseLayer(V.input, V.t, { filters: [filt("bandpass", 1700, 1.3)], peak: 0.6 * blastAmp, attack: 0.001, dur: 0.05 });
      }
      if (k.mech.length) {
        const mi = Math.floor(E.rand() * k.mech.length) % k.mech.length;
        const mechDb = own ? (P.suppressed ? -22 : -24) : -36;   // the action sits next to the shooter's ear
        playBuf(V.input, k.mech[mi], V.t, amp * dbToGain(mechDb) * (0.9 + 0.2 * E.rand()));
      }
      subDrop(V.lfe, V.t, c.lfeHz || 50, P.sub[0] * jitter, P.sub[1]);
      if (P.motor) noiseLayer(V.input, V.t, { filters: [filt("lowpass", 1800)], peak: 0.35 * amp, attack: 0.08, dur: 0.9 });
      // image sources (ground + walls) of the blast
      if (c.pos && E.world) {
        for (const im of imageSources(c.pos, lis)) {
          const ig = ctx.createGain(); ig.gain.value = clampf(c.gain, 0, 1) * im.gain;
          const il = filt("lowpass", clampf(Math.min(im.lp, c.lowpass || 20000), 200, 20000), 0.5);
          ig.connect(il);
          renderObject(il, "weapons", E.renderer === "none" ? null : im.pos, { end: V.t + im.delay + 1, cheap: true });
          playBuf(ig, k.blast[vi], V.t + im.delay, blastAmp, rate);
        }
      }
      // the supersonic crack, heard ahead of the blast downrange
      let crack = null;
      if (c.dir && c.pos && P.v > C_SOUND && !c.subsonic) {
        const mc = machCrack(c.pos, c.dir, P.v, lis, c.range === undefined ? 400 : c.range);
        if (mc) crack = playCrack(c, P, mc, t, amp);
      }
      // the peak level she hears (blast or crack, whichever is louder), for
      // the automatic mix
      const level = Math.max(clampf(c.gain, 0, 1) * blastAmp, crack ? crack.gain : 0);
      return { t: V.t, crack, level };
    }
    function playCrack(c, P, mc, t0, amp) {
      const W = whitham(mc.M, P.d, P.l, mc.miss);
      const level = profileLevel(P);
      let a = level * W.P / P.P1;
      if (E.world) a *= occlusion(E.world, mc.point, E.listener.pos).trans;
      a = clampf(a, 0, 1);
      const fs = ctx.sampleRate, n = Math.max(2, Math.round(W.T * fs));
      const d = new Float32Array(n + Math.round(0.012 * fs));
      for (let i = 0; i <= n; i++) d[i] = 1 - 2 * (i / n);       // the N-wave
      for (let i = n + 1; i < d.length; i++) d[i] = 0;
      // the ground reflection of the shock, ~1-3 ms behind
      const gd = Math.round((0.0012 + 0.002 * E.rand()) * fs);
      for (let i = 0; i <= n && gd + i < d.length; i++) d[gd + i] += 0.6 * (1 - 2 * (i / n));
      const cc = { gain: a, lowpass: c.lowpass, rt60: Math.min(c.rt60 || 0.3, 0.6), pos: mc.point };
      const V = voiceChain(cc, "weapons", t0 + mc.t, { noDelay: true, dur: 0.2, echo: 0.5 });
      playBuf(V.input, bufferOf(d), V.t, 1);
      noiseLayer(V.input, V.t, { filters: [filt("highpass", 4500)], peak: 0.3, attack: 0.0002, dur: 0.006 });
      return { t: V.t, at: mc.t, point: mc.point, miss: mc.miss, gain: a, T: W.T, blastT: mc.blastT };
    }

    // Plays one cue: {kind, gain, lowpass, rt60, lfe, lfeHz, delay, pos, ducks,
    // weapon?, dir?, range?, scale?, surface?, own?, bus?} at ctx time `at`
    // (default: now). Returns the time the listener hears it start.
    E.play = function (c, at) {
      if (!c || !(SYN[c.kind] || GUN_KINDS[c.kind] || c.kind === SOUND.Flashbang)) return -1;
      const now = at !== undefined ? at : ctx.currentTime;
      const t = now + (c.delay || 0);
      if (c.ducks) E.duck(t - K.duckHoldSub / K.subPerSec);
      const busId = c.bus && E.bus[c.bus] ? c.bus : (KIND_BUS[c.kind] || "sfx");
      let heard = t, info = null;
      if (GUN_KINDS[c.kind] || c.kind === SOUND.Flashbang) {
        const P = WEAPONS[c.weapon] || WEAPONS[KIND_WEAPON[c.kind]];
        info = playGun(c, t, P);
        heard = info.t;
        if (c.kind === SOUND.Flashbang) {
          const V = voiceChain(Object.assign({}, c, { lfe: 0 }), busId, t, { dur: 2.6 });
          noiseLayer(V.input, V.t, { filters: [filt("highpass", 1200)], peak: 1.0, attack: 0.0005, dur: 0.05 });
          toneLayer(V.input, V.t + 0.02, { f0: 4200, peak: 0.18, attack: 0.05, dur: 2.5 });                          // tinnitus
        }
        autoOnVoice(busId, info.crack ? Math.min(info.crack.t, heard) : heard, info.level, 0.3, c.kind);
      } else {
        const V = voiceChain(c, busId, t, { dur: VOICE_LEN[c.kind] || 1 });
        SYN[c.kind](V.input, V.lfe, V.t, c);
        heard = V.t;
        autoOnVoice(busId, heard, clampf(c.gain, 0, 1), VOICE_LEN[c.kind], c.kind);
      }
      E.voices++;
      E.played[c.kind] = (E.played[c.kind] || 0) + 1;
      E.lastCue = { kind: c.kind, t: heard, gain: c.gain, lowpass: c.lowpass, lfe: c.lfe, rt60: c.rt60, bus: busId,
                    weapon: c.weapon || (GUN_KINDS[c.kind] ? KIND_WEAPON[c.kind] : undefined), crack: info && info.crack ? info.crack : null };
      return heard;
    };
    E.busFor = (kind) => KIND_BUS[kind] || "sfx";
    // UI feedback on the ui bus: a short tick or a two-note confirm
    E.playUi = function (name, at) {
      const t = at !== undefined ? at : ctx.currentTime;
      const g = ctx.createGain(); g.gain.value = 0.5; g.connect(E.ui);
      if (name === "confirm") { toneLayer(g, t, { f0: 880, peak: 0.25, attack: 0.002, dur: 0.06 }); toneLayer(g, t + 0.07, { f0: 1320, peak: 0.22, attack: 0.002, dur: 0.08 }); }
      else noiseLayer(g, t, { filters: [filt("bandpass", 3500, 2)], peak: 0.3, attack: 0.0005, dur: 0.012 });
      return t;
    };
    // Hitstop: -24 dB on ambient + music for 120 ms from `t`, 60 ms release.
    E.duck = function (t) {
      const g = dbToGain(K.duckDb);
      for (const [bus, base] of [[E.ambient, E.baseGain.ambient], [E.music, E.baseGain.music]]) {
        const p = bus.gain;
        p.cancelScheduledValues(t);
        p.setValueAtTime(base * g, t);
        p.setValueAtTime(base * g, t + K.duckHoldSub / K.subPerSec);
        p.linearRampToValueAtTime(base, t + (K.duckHoldSub + K.duckReleaseSub) / K.subPerSec);
      }
      E.ducks++;
      E.lastDuckAt = t;
    };
    E.setMuted = function (m) { E.muted = !!m; E.master.gain.setTargetAtTime(m ? 0 : 1, ctx.currentTime, 0.03); E.lfe.gain.setTargetAtTime(m ? 0 : 1, ctx.currentTime, 0.03); };

    // ---- the rain bed + city hum on the ambient bus ----
    E.ambientOn = false;
    E.startAmbient = function (t) {
      if (E.ambientNodes) return;
      const at = t !== undefined ? t : ctx.currentTime;
      const s = ctx.createBufferSource(); s.buffer = E.pink; s.loop = true;
      const hp = filt("highpass", 380), lp = filt("lowpass", 7200);
      const g = ctx.createGain(); g.gain.value = 0.5;
      s.connect(hp); hp.connect(lp); lp.connect(g); g.connect(E.ambient);
      const hum = osc("sine", 55, at, 1e6), hum2 = osc("sine", 110, at, 1e6);
      const hg = ctx.createGain(); hg.gain.value = 0.02;
      hum.connect(hg); hum2.connect(hg); hg.connect(E.ambient);
      s.start(at);
      E.ambientNodes = [s, hum, hum2];
      E.ambientOn = true;
    };

    // ---- the drill beat (music bus; the 808's clean sub through the music
    // bus's LFE follower) ----
    const D = E.drill = { on: false, tier: 0, nextBar: 0, nextTime: 0, scheduled: [] };
    const musicLfe = () => { const g = ctx.createGain(); g.connect(E.bus.music.fx, 0, 4); return g; };
    function v808(t, e, tier) {
      const f = midiHz(e.note), dur = e.dur * DRILL.step;
      const o = ctx.createOscillator(); o.type = "sine";
      o.frequency.setValueAtTime(f * 2.0, t);
      o.frequency.exponentialRampToValueAtTime(f, t + 0.03);                           // the punch
      if (e.slideTo !== undefined) {
        o.frequency.setValueAtTime(f, t + Math.max(0.04, dur * 0.4));
        o.frequency.exponentialRampToValueAtTime(midiHz(e.slideTo), t + dur * 0.75);    // the glide
      }
      const g = ctx.createGain();
      g.gain.setValueAtTime(0.0001, t);
      g.gain.linearRampToValueAtTime(e.vel, t + 0.005);
      g.gain.setValueAtTime(e.vel, t + dur * 0.7);
      g.gain.exponentialRampToValueAtTime(0.001, t + dur + 0.08);
      const sh = ctx.createWaveShaper(); sh.curve = softClipCurve(1.5 + 0.35 * tier);
      const lp = filt("lowpass", 380 + 40 * tier);
      o.connect(g); g.connect(sh); sh.connect(lp); lp.connect(E.music);
      const sg = musicLfe(); sg.gain.value = 0.8 / 0.55;                                 // the clean sub -> LFE (0.8 at the default music fader)
      g.connect(sg);
      o.start(t); o.stop(t + dur + 0.12);
    }
    function vHat(t, e, open) {
      noiseLayer(E.music, t, { filters: [filt("highpass", 7200), filt("bandpass", 10000, 0.8)], peak: e.vel, attack: 0.0005, dur: open ? 0.22 : 0.035 });
    }
    function vSnare(t, e) {
      noiseLayer(E.music, t, { filters: [filt("bandpass", 1850, 0.8)], peak: e.vel, attack: 0.001, dur: 0.16 });
      for (let k = 1; k < 3; k++) noiseLayer(E.music, t + 0.009 * k, { filters: [filt("bandpass", 1500, 1)], peak: e.vel * 0.5, attack: 0.0005, dur: 0.02 });
      toneLayer(E.music, t, { type: "triangle", f0: 195, f1: 170, peak: e.vel * 0.4, dur: 0.08 });
    }
    function vKick(t, e) { toneLayer(E.music, t, { f0: 125, f1: 46, sweep: 0.06, peak: e.vel, dur: 0.16 }); }
    function vStab(t, e, tier) {
      const lp = filt("lowpass", 900 + 260 * tier, 1.2);
      const g = ctx.createGain(); env(g, t, e.vel, 0.004, e.dur * DRILL.step + 0.15);
      lp.connect(g); g.connect(E.music);
      for (const n of e.notes) for (const det of [-7, 7]) {
        const o = osc("sawtooth", midiHz(n), t, e.dur * DRILL.step + 0.2); o.detune.value = det;
        const og = ctx.createGain(); og.gain.value = 0.18; o.connect(og); og.connect(lp);
      }
    }
    function vBell(t, e) {
      const f = midiHz(e.note);
      toneLayer(E.music, t, { f0: f, peak: e.vel, attack: 0.002, dur: 1.2 });
      toneLayer(E.music, t, { f0: f * 2.76, peak: e.vel * 0.35, attack: 0.002, dur: 0.5 });
    }
    function vPad(t, e) {
      const dur = e.dur * DRILL.step;
      const lp = filt("lowpass", 650);
      const g = ctx.createGain();
      g.gain.setValueAtTime(0.0001, t); g.gain.linearRampToValueAtTime(e.vel * 0.5, t + 0.4);
      g.gain.setValueAtTime(e.vel * 0.5, t + dur - 0.2); g.gain.linearRampToValueAtTime(0.0001, t + dur + 0.1);
      lp.connect(g); g.connect(E.music);
      for (const n of e.notes) for (const det of [-9, 9]) { const o = osc("sawtooth", midiHz(n), t, dur + 0.15); o.detune.value = det; o.connect(lp); }
    }
    // Schedules one bar at ctx time t; returns its events with absolute times.
    // With the music bus switched fully off the events are still returned (the
    // beat keeps its place) but no voices are built.
    D.scheduleBar = function (bar, t, tier) {
      const out = [];
      const silent = E.mix.musicOff === true;
      for (const e of drillPattern(tier, bar)) {
        const at = t + e.step * DRILL.step;
        if (!silent) {
          switch (e.type) {
            case "808": v808(at, e, tier); break;
            case "hat": vHat(at, e, false); break;
            case "openhat": vHat(at, e, true); break;
            case "snare": vSnare(at, e); break;
            case "kick": vKick(at, e); break;
            case "stab": vStab(at, e, tier); break;
            case "bell": vBell(at, e); break;
            case "pad": vPad(at, e); break;
            default: break;
          }
        }
        out.push(Object.assign({ time: at, bar }, e));
      }
      return out;
    };
    D.start = function (t) { D.on = true; D.nextBar = 0; D.nextTime = (t !== undefined ? t : ctx.currentTime) + 0.05; };
    D.stop = function () { D.on = false; };
    D.setTier = function (tier) { D.tier = Math.max(0, Math.min(6, Math.floor(tier || 0))); E.heatTier = D.tier; };
    // Keeps 0.25 s of beat scheduled ahead of `now` (call every frame).
    D.pump = function (now) {
      if (!D.on) return 0;
      const t = now !== undefined ? now : ctx.currentTime;
      let n = 0;
      while (D.nextTime < t + 0.25 && n < 4) {
        D.scheduled = D.scheduleBar(D.nextBar, D.nextTime, D.tier);
        D.nextBar++; D.nextTime += DRILL.bar; n++;
      }
      return n;
    };

    // ---- the mix: applying a resolved mix, reading meters ----
    // A resolved mix (GFMixer.resolve): {automix, ceilingDb, master: {faderDb,
    // autoGainDb}, strips: {id: {faderDb, pan, sendDb, dryOn, fxOn, auto, eq:
    // {lowHz, lowDb, midHz, midDb, midQ, highHz, highDb}, comp: {threshold,
    // ratio, attack, release, knee, makeup}}}}
    function setStrip(id, p) {
      const S = E.bus[id];
      if (!S || !p) return;
      S.faderDb = p.faderDb === undefined ? S.faderDb : p.faderDb;
      S.dryOn = p.dryOn !== false; S.fxOn = p.fxOn !== false;
      const lvl = dbg(S.faderDb);
      setP(S.fader.gain, lvl);
      setP(S.mute.gain, S.dryOn ? 1 : 0);
      if (S.def.kind === "lfe") return;
      if (S.fxLevel) setP(S.fxLevel.gain, S.fxOn ? lvl * dbg(S.autoGainDb) : 0);
      if (S.send) setP(S.send.gain, dbg(p.sendDb === undefined ? -Infinity : p.sendDb));
      for (const pn of S.pans) setP(pn.pan, clampf(+p.pan || 0, -1, 1));
      const q = p.eq || {};
      S.eqLow.frequency.value = clampf(q.lowHz || 120, 20, 1000); setP(S.eqLow.gain, clampf(q.lowDb || 0, -24, 24));
      S.eqMid.frequency.value = clampf(q.midHz || 1000, 100, 12000); S.eqMid.Q.value = clampf(q.midQ || 0.9, 0.1, 18); setP(S.eqMid.gain, clampf(q.midDb || 0, -24, 24));
      S.eqHigh.frequency.value = clampf(q.highHz || 8000, 1000, 18000); setP(S.eqHigh.gain, clampf(q.highDb || 0, -24, 24));
      const cp = p.comp || {};
      const T = clampf(cp.threshold === undefined ? 0 : cp.threshold, -60, 0), R = clampf(cp.ratio || 1, 1, 20), Kn = clampf(cp.knee || 0, 0, 40);
      for (const c of S.comps) {
        c.threshold.value = T; c.ratio.value = R; c.knee.value = Kn;
        c.attack.value = clampf(cp.attack === undefined ? 0.003 : cp.attack, 0, 1); c.release.value = clampf(cp.release === undefined ? 0.15 : cp.release, 0.01, 1);
      }
      setP(S.makeup.gain, dbToGain(clampf(cp.makeup || 0, -24, 24) - autoMakeupDb(T, R, Kn)));
      const wasAuto = S.auto;
      S.auto = !!p.auto;
      if (wasAuto && !S.auto) { S.duckLane.reset(); S.eqLane.reset(); S.hiLane.reset(); }
    }
    E.mix.setStrip = setStrip;
    E.mix.setAutoGain = function (id, db) {
      if (id === "master") {
        E.mix.masterAutoDb = clampf(db, -12, 12);
        setP(E.masterAuto.gain, dbToGain(E.mix.masterAutoDb), 0.5);
        setP(E.lfeMaster.gain, dbg(E.mix.masterFaderDb === undefined ? 0 : E.mix.masterFaderDb) * dbToGain(E.mix.masterAutoDb), 0.5);
        return;
      }
      const S = E.bus[id];
      if (!S || !S.autoGain) return;
      S.autoGainDb = clampf(db, -24, 12);
      setP(S.autoGain.gain, dbToGain(S.autoGainDb), 0.3);
      if (S.fxLevel) setP(S.fxLevel.gain, S.fxOn ? dbg(S.faderDb) * dbToGain(S.autoGainDb) : 0, 0.3);
    };
    E.mix.apply = function (R) {
      if (!R) return;
      E.mix.lastResolved = R;
      E.mix.automix = !!R.automix;
      for (const id of BUS_IDS) setStrip(id, R.strips[id]);
      const m = R.master || {};
      E.mix.masterFaderDb = m.faderDb === undefined ? 0 : m.faderDb;
      E.mix.masterAutoDb = m.autoGainDb || 0;
      setP(E.masterFader.gain, dbg(E.mix.masterFaderDb));
      setP(E.masterAuto.gain, dbToGain(E.mix.masterAutoDb));
      setP(E.lfeMaster.gain, dbg(E.mix.masterFaderDb) * dbToGain(E.mix.masterAutoDb));
      if (R.ceilingDb !== undefined && R.ceilingDb !== E.ceilingDb) E.setCeiling(R.ceilingDb);
      const mu = R.strips.music || {};
      E.mix.musicOff = mu.faderDb === -Infinity || mu.dryOn === false && mu.fxOn === false;
      if (!E.mix.automix) for (const id of BUS_IDS) { const S = E.bus[id]; if (S.duckLane) { S.duckLane.reset(); S.eqLane.reset(); S.hiLane.reset(); } }
    };
    // the flat mix: legacy bus levels, everything else neutral
    function flatMix() {
      const strips = {};
      for (const d of BUS_DEFS) strips[d.id] = { faderDb: d.flat, pan: 0, sendDb: -Infinity, dryOn: true, fxOn: true, auto: false,
                                                 eq: { lowHz: 120, lowDb: 0, midHz: 1000, midDb: 0, midQ: 0.9, highHz: 8000, highDb: 0 },
                                                 comp: { threshold: 0, ratio: 1, attack: 0.003, release: 0.15, knee: 0, makeup: 0 } };
      return { automix: false, ceilingDb: -1, master: { faderDb: 0, autoGainDb: 0 }, strips };
    }
    E.mix.flat = flatMix;
    const GM = root.GFMixer;
    let initial;
    if (opts.mix && typeof opts.mix === "object") initial = opts.mix;
    else if (opts.mix === "flat" || !GM || !GM.resolve) initial = flatMix();
    else initial = GM.resolve(GM.defaults(), { channels: N });
    E.mix.apply(initial);

    // peak = the highest sample on any channel; RMS = the summed power of the
    // channels (a centred sound reads the same in stereo and 5.1), the LFE
    // left out on the master; both over the last 1024 samples (~21 ms)
    const meterBuf = new Float32Array(1024);
    function readMeter(m) {
      let pk = 0, pw = 0;
      m.ans.forEach((an, c) => {
        an.getFloatTimeDomainData(meterBuf);
        let s = 0;
        for (let i = 0; i < meterBuf.length; i++) { const v = meterBuf[i]; const a = v < 0 ? -v : v; if (a > pk) pk = a; s += v * v; }
        if (c !== m.skip) pw += s / meterBuf.length;
      });
      return { peakDb: 20 * Math.log10(Math.max(1e-9, pk)), rmsDb: 10 * Math.log10(Math.max(1e-18, pw)) };
    }
    if (!E.masterMeter) E.masterMeter = meterFor("master_meter", E.clip, N, N > 2 ? LAY.lfe : -1);
    // Everything the automatic mix is doing right now, for the mixer's readouts
    E.mix.status = function (at) {
      const t = at !== undefined ? at : ctx.currentTime;
      const buses = {};
      for (const id of BUS_IDS) {
        const S = E.bus[id], m = readMeter(S.meter);
        let gr = 0;
        for (const c of S.comps || []) gr = Math.min(gr, c.reduction || 0);
        buses[id] = { peakDb: m.peakDb, rmsDb: m.rmsDb, grDb: gr, auto: !!S.auto, dryOn: S.dryOn, fxOn: S.fxOn, faderDb: S.faderDb,
                      autoGainDb: S.autoGainDb || 0,
                      duckDb: S.duckLane ? 20 * Math.log10(Math.max(1e-6, S.duckLane.value(t))) : 0,
                      autoEqDb: S.eqLane ? S.eqLane.value(t) : 0, autoHiDb: S.hiLane ? S.hiLane.value(t) : 0 };
      }
      const m = readMeter(E.masterMeter);
      let lim = 0;
      for (const L of limiters) lim = Math.min(lim, limiterGr(L));
      E.objects = E.objects.filter((ob) => ob.end > ctx.currentTime);
      return { t, output: E.output.id, buses, master: { peakDb: m.peakDb, rmsDb: m.rmsDb, limiterDb: lim, autoGainDb: E.mix.masterAutoDb || 0,
               faderDb: E.mix.masterFaderDb || 0, ceilingDb: E.ceilingDb },
               objects: { live: E.objects.length, hrtf: E.objects.filter((o) => o.hrtf).length }, automix: E.mix.automix };
    };

    E.graph = function () {
      return { surround: E.surround, channels: dest.channelCount, output: E.output.id, renderer: E.renderer,
               nodes: E.graphNodes.slice(), edges: E.graphEdges.slice(), buses: BUS_IDS.slice(),
               lfeCutoffHz: E.lfeLow.frequency.value, lfeHighpassHz: E.lfeHigh.frequency.value,
               rooms: E.rooms.map((r) => ({ rt60: r.rt, seconds: r.cv.buffer ? r.cv.buffer.duration : 0 })) };
    };
    return E;
  }

  // Offline render helper: builds an engine on an OfflineAudioContext, lets
  // `fn(E)` schedule into it and resolves with the rendered AudioBuffer. It
  // renders with the flat mix (unity strips, 1:1 compressors, no automatic
  // mixing) unless opts.mix says otherwise, so a voice can be measured on its
  // own; opts.suspend = [[t, fn(E, ctx)], ...] runs code at render times.
  function renderOffline(OfflineCtor, seconds, channels, fn, opts) {
    const sr = (opts && opts.sampleRate) || 48000;
    const ctx = new OfflineCtor({ numberOfChannels: channels, length: Math.ceil(seconds * sr), sampleRate: sr });
    const E = createEngine(ctx, Object.assign({ surround: channels >= 6, panning: "equalpower", mix: "flat" }, opts || {}));
    const info = fn(E, ctx) || {};
    for (const [t, f] of (opts && opts.suspend) || []) {
      ctx.suspend(t).then(() => { f(E, ctx, info); ctx.resume(); });
    }
    return ctx.startRendering().then((buf) => ({ buf, E, info }));
  }

  root.GFAcoustics = GFAcoustics;
  root.GFAudio = { createEngine, renderOffline, drillPattern, DRILL, mulberry32, midiHz, dbToGain, SOUND,
                   LAYOUTS, OUTPUT_IDS, resolveOutput, BUS_DEFS, BUS_IDS, KIND_BUS, AUTO_RULES, WEAPONS, KIND_WEAPON,
                   LIVE_WEAPON_PROFILE, CASINGS, SURFACES, ACTIONS, machCrack, whitham, airDb, airCutoff, kWeighting,
                   bs1770Weight, vbapRing, profileLevel, autoMakeupDb, blastKernelData, mechKernelData };
})(typeof window !== "undefined" ? window : globalThis);
