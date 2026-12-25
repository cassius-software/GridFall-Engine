/* ===========================================================================
   viewer/shared/gridfall_mixer.js - the mixer: model, automatic mix, options
   panel, persistence

   Injected by scripts/pack_viewer.py right after gridfall_audio.js. The audio
   graph (channel strips, lanes, limiter, object renderer) lives in GFAudio;
   this file decides what the strips should be doing:

   model     the settings a player owns (per bus: AUTO / MANUAL, fader in dB
             with a true OFF, pan, mute, solo, send, 3-band EQ, compressor;
             master fader, ceiling, loudness target, output mode, presets) and
             resolve(), which turns them into strip parameters - DAW solo
             logic included (the reverb return and the LFE are solo-safe: they
             keep sounding for a soloed source and solo upstream themselves).
   automix   the realtime half of the automatic mix: a K-weighted loudness
             meter (ITU-R BS.1770 momentary / short-term / gated integrated,
             the integrated value kept as a histogram) and a feed-forward
             master loudness rider that measures the program before the
             master fader. It runs at 10 Hz; with the panel closed no meters
             are read. The sample-accurate half (ducking, adaptive EQ) runs
             inside GFAudio when a sound starts.
   panel     the options UI: vertical channel strips (meter, fader, mute,
             solo, AUTO/MANUAL, pan, send) and an inspector for the selected
             strip's EQ and compressor, presets, output mode. Mouse, touch and
             keyboard; built only when first opened, hidden (display: none)
             when closed.
   store     localStorage under "gridfall.mixer.v1"; every access is wrapped,
             so a page with storage blocked just runs on the defaults. Solo
             is never stored.
   =========================================================================== */
(function (root) {
  "use strict";

  const KEY = "gridfall.mixer.v1";
  const VERSION = 1;
  const clamp = (v, lo, hi) => (v < lo ? lo : v > hi ? hi : v);
  const num = (v, d) => (typeof v === "number" && isFinite(v) ? v : d);
  const dbToGain = (db) => Math.pow(10, db / 20);

  // ---- buses -----------------------------------------------------------------
  const BUSES = [
    { id: "music", label: "MUSIC", kind: "bed", color: "#b57bff", eq: true, comp: true, pan: true, send: true },
    { id: "ambient", label: "AMBIENT", kind: "bed", color: "#46d9ff", eq: true, comp: true, pan: true, send: true },
    { id: "sfx", label: "SFX", kind: "object", color: "#c8d6e5", eq: true, comp: true, pan: true, send: true },
    { id: "weapons", label: "WEAPONS", kind: "object", color: "#ff2b3d", eq: true, comp: true, pan: true, send: true },
    { id: "voice", label: "VOICE", kind: "object", color: "#37ff8b", eq: true, comp: true, pan: true, send: true },
    { id: "ui", label: "UI", kind: "bed", color: "#6b7f95", eq: true, comp: true, pan: true, send: true },
    { id: "reverb", label: "REVERB", kind: "return", color: "#ffb347", eq: true, comp: true, pan: true, send: false, safe: true },
    { id: "lfe", label: "LFE", kind: "lfe", color: "#ff8a3d", eq: false, comp: false, pan: false, send: false, safe: true },
  ];
  const BUS_IDS = BUSES.map((b) => b.id);
  const BUS = Object.create(null);
  BUSES.forEach((b) => { BUS[b.id] = b; });
  const FLAT_DB = { music: -5.19, ambient: -6.02, sfx: -0.92, weapons: -0.92, voice: 0, ui: -8, reverb: -4.44, lfe: 0 };

  const EQ = (lowHz, lowDb, midHz, midDb, midQ, highHz, highDb) => ({ lowHz, lowDb, midHz, midDb, midQ, highHz, highDb });
  const COMP = (threshold, ratio, attack, release, knee, makeup) => ({ threshold, ratio, attack, release, knee, makeup });
  const COMP_OFF = () => COMP(0, 1, 0.003, 0.15, 0, 0);
  // What AUTO runs on each bus (and what MANUAL starts from)
  const AUTO_PROFILES = {
    music: { eq: EQ(100, 0, 2500, -1.5, 0.8, 9000, 0), comp: COMP(-20, 2, 0.02, 0.25, 6, 1.5) },
    ambient: { eq: EQ(120, 0, 800, 0, 0.9, 7000, -2), comp: COMP(-24, 2, 0.05, 0.4, 8, 1) },
    sfx: { eq: EQ(90, 1, 1000, 0, 0.9, 9000, 0), comp: COMP(-16, 2.5, 0.005, 0.15, 6, 1) },
    weapons: { eq: EQ(110, 1.5, 2800, 0, 1.0, 9500, -1), comp: COMP(-14, 3, 0.002, 0.12, 6, 2) },
    voice: { eq: EQ(200, -6, 2500, 3, 0.9, 8000, -2), comp: COMP(-22, 3, 0.005, 0.18, 6, 4) },
    ui: { eq: EQ(120, 0, 1000, 0, 0.9, 8000, 0), comp: COMP_OFF() },
    reverb: { eq: EQ(200, -3, 1000, 0, 0.9, 7000, -2), comp: COMP(-24, 1.5, 0.02, 0.3, 10, 0) },
    lfe: { eq: EQ(120, 0, 1000, 0, 0.9, 8000, 0), comp: COMP_OFF() },
  };
  // a style bends the AUTO dynamics: night = small dynamic range, cinematic = wide
  function styled(id, style) {
    const p = AUTO_PROFILES[id];
    const eq = Object.assign({}, p.eq), comp = Object.assign({}, p.comp);
    if (comp.ratio > 1 && style === "night") {
      comp.threshold = Math.min(comp.threshold, -32); comp.ratio = Math.max(comp.ratio, 5);
      comp.attack = Math.min(comp.attack, 0.003); comp.release = 0.2; comp.makeup = comp.makeup + 6;
    } else if (comp.ratio > 1 && style === "cinematic") {
      comp.threshold = Math.min(0, comp.threshold + 6); comp.ratio = Math.max(1.3, comp.ratio * 0.6); comp.makeup = comp.makeup * 0.5;
    }
    return { eq, comp };
  }

  // ---- settings ----------------------------------------------------------------
  function busDefaults(id) {
    const a = AUTO_PROFILES[id];
    return { mode: "auto", faderDb: FLAT_DB[id], pan: 0, mute: false, solo: false,
             sendDb: id === "music" ? -18 : id === "voice" ? -16 : -Infinity,
             eq: Object.assign({}, a.eq), comp: Object.assign({}, a.comp) };
  }
  function defaults() {
    const buses = {};
    for (const id of BUS_IDS) buses[id] = busDefaults(id);
    return { v: VERSION, preset: "Default", modified: false, automix: true, output: "auto", style: "normal",
             loudnessTarget: -24, ceilingDb: -1, master: { faderDb: 0, mute: false, mode: "auto" }, buses };
  }
  const PRESETS = {
    "Default": () => defaults(),
    "Headphones": () => { const s = defaults(); s.output = "headphones"; s.buses.reverb.faderDb = -6.4; s.buses.lfe.faderDb = -3; return s; },
    "Night": () => {
      const s = defaults(); s.style = "night"; s.ceilingDb = -3;
      s.buses.lfe.faderDb = -8; s.buses.weapons.faderDb = -3; s.buses.music.faderDb = -8; s.buses.voice.faderDb = 2; s.buses.sfx.faderDb = -2;
      return s;
    },
    "Music off": () => { const s = defaults(); s.buses.music.faderDb = -Infinity; return s; },
    "Cinematic": () => {
      const s = defaults(); s.style = "cinematic";
      s.buses.music.faderDb = -3.5; s.buses.lfe.faderDb = 3; s.buses.reverb.faderDb = -2.5; s.buses.weapons.faderDb = 0;
      return s;
    },
  };
  const PRESET_NAMES = Object.keys(PRESETS);
  function preset(name) {
    const f = PRESETS[name] || PRESETS.Default;
    const s = f();
    s.preset = PRESETS[name] ? name : "Default";
    s.modified = false;
    return s;
  }

  // Validates anything (e.g. a stored blob) into a complete settings object.
  function sanitize(o) {
    const d = defaults();
    if (!o || typeof o !== "object") return d;
    const db = (v, dflt, lo, hi) => (v === "-inf" || v === -Infinity || v === null ? -Infinity : clamp(num(v, dflt), lo, hi));
    const s = d;
    s.preset = typeof o.preset === "string" && (PRESETS[o.preset] || o.preset === "Custom") ? o.preset : "Default";
    s.modified = !!o.modified;
    s.automix = o.automix !== false;
    const outs = ["auto", "headphones", "stereo", "5.1", "7.1", "7.1.4"];
    s.output = outs.indexOf(o.output) >= 0 ? o.output : "auto";
    s.style = ["normal", "night", "cinematic"].indexOf(o.style) >= 0 ? o.style : "normal";
    s.loudnessTarget = clamp(num(o.loudnessTarget, -24), -36, -12);
    s.ceilingDb = clamp(num(o.ceilingDb, -1), -12, 0);
    if (o.master && typeof o.master === "object") {
      s.master.faderDb = db(o.master.faderDb, 0, -120, 6);
      s.master.mute = !!o.master.mute;
      s.master.mode = o.master.mode === "manual" ? "manual" : "auto";
    }
    const ob = o.buses && typeof o.buses === "object" ? o.buses : {};
    for (const id of BUS_IDS) {
      const b = ob[id], t = s.buses[id];
      if (!b || typeof b !== "object") continue;
      t.mode = b.mode === "manual" ? "manual" : "auto";
      t.faderDb = db(b.faderDb, t.faderDb, -120, 6);
      t.pan = clamp(num(b.pan, 0), -1, 1);
      t.mute = !!b.mute;
      t.solo = false;                    // solo is for listening now: it never comes back from storage
      t.sendDb = db(b.sendDb, t.sendDb, -120, 6);
      if (b.eq && typeof b.eq === "object") {
        const q = b.eq, e = t.eq;
        e.lowHz = clamp(num(q.lowHz, e.lowHz), 20, 1000); e.lowDb = clamp(num(q.lowDb, e.lowDb), -24, 24);
        e.midHz = clamp(num(q.midHz, e.midHz), 100, 12000); e.midDb = clamp(num(q.midDb, e.midDb), -24, 24); e.midQ = clamp(num(q.midQ, e.midQ), 0.1, 18);
        e.highHz = clamp(num(q.highHz, e.highHz), 1000, 18000); e.highDb = clamp(num(q.highDb, e.highDb), -24, 24);
      }
      if (b.comp && typeof b.comp === "object") {
        const q = b.comp, c = t.comp;
        c.threshold = clamp(num(q.threshold, c.threshold), -60, 0); c.ratio = clamp(num(q.ratio, c.ratio), 1, 20);
        c.attack = clamp(num(q.attack, c.attack), 0, 1); c.release = clamp(num(q.release, c.release), 0.01, 1);
        c.knee = clamp(num(q.knee, c.knee), 0, 40); c.makeup = clamp(num(q.makeup, c.makeup), -24, 24);
      }
    }
    return s;
  }
  // JSON has no -Infinity: OFF travels as "-inf". Solo is not saved: a solo
  // left on would silence the game in the next session.
  const toJSON = (s) => JSON.stringify(s, (k, v) => (v === -Infinity ? "-inf" : k === "solo" ? false : v));
  const fromJSON = (txt) => sanitize(JSON.parse(txt));

  // Settings -> what each strip does. info: {autoGainDb (master rider)}
  function resolve(s, info) {
    s = s || defaults();
    info = info || {};
    const B = s.buses;
    const anySolo = BUS_IDS.some((id) => B[id].solo);
    const soloedSource = BUS_IDS.some((id) => B[id].solo && !BUS[id].safe);
    const returnSolo = B.reverb.solo || B.lfe.solo;
    const strips = {};
    for (const id of BUS_IDS) {
      const b = B[id], safe = !!BUS[id].safe;
      const auto = !!s.automix && b.mode === "auto";
      const prof = auto ? styled(id, s.style) : { eq: b.eq, comp: b.comp };
      strips[id] = {
        faderDb: b.faderDb, pan: BUS[id].pan ? b.pan : 0, sendDb: BUS[id].send ? b.sendDb : -Infinity,
        dryOn: !b.mute && (!anySolo || b.solo || (safe && soloedSource)),
        fxOn: !b.mute && (!anySolo || b.solo || returnSolo),
        auto, eq: Object.assign({}, prof.eq), comp: Object.assign({}, prof.comp),
      };
    }
    return { automix: !!s.automix, ceilingDb: s.ceilingDb, loudnessTarget: s.loudnessTarget,
             master: { faderDb: s.master.mute ? -Infinity : s.master.faderDb,
                       autoGainDb: s.automix && s.master.mode === "auto" ? (info.autoGainDb || 0) : 0 },
             strips };
  }

  // ---- persistence (storage may be absent or throw on every access) ----------
  function getStorage(provider) {
    try {
      const st = typeof provider === "function" ? provider() : provider !== undefined ? provider
        : (typeof root.localStorage !== "undefined" ? root.localStorage : null);
      return st || null;
    } catch (e) { return null; }
  }
  const store = {
    key: KEY,
    load(provider) {
      try {
        const st = getStorage(provider);
        if (!st) return null;
        const txt = st.getItem(KEY);
        return txt ? fromJSON(txt) : null;
      } catch (e) { return null; }
    },
    save(s, provider) {
      try {
        const st = getStorage(provider);
        if (!st) return false;
        st.setItem(KEY, toJSON(s));
        return true;
      } catch (e) { return false; }
    },
    clear(provider) { try { const st = getStorage(provider); if (st) st.removeItem(KEY); return !!st; } catch (e) { return false; } },
  };

  // ---- loudness (ITU-R BS.1770-4 / EBU Tech 3341 windows) -------------------
  // Fed with K-weighted, channel-weighted mean squares and frame counts; keeps
  // 100 ms sub-blocks. momentary = last 400 ms, short-term = last 3 s,
  // integrated = 400 ms blocks (75 % overlap) gated at -70 LUFS absolute and
  // -10 LU relative, long-term = the same gating over the last 30 s.
  // Integrated loudness is kept as a histogram of block loudness (0.1 LU
  // bins from -70 to +30 LUFS, with each bin's summed energy), so reading it
  // costs the same after an hour as after a minute; the relative gate is
  // applied at bin resolution (a block within 0.1 LU of the gate may land on
  // the wrong side of it). The sub-blocks themselves are kept in a ring of
  // the last 30 s.
  function createLoudness(sampleRate) {
    const RING = 300, BINS = 1000;
    const L = { sr: sampleRate || 48000, ring: new Float64Array(RING), n: 0, accE: 0, accN: 0, total: 0,
                hN: new Float64Array(BINS), hE: new Float64Array(BINS), blocks: 0, blockE: 0 };
    const lufs = (ms) => (ms > 0 ? -0.691 + 10 * Math.log10(ms) : -Infinity);
    const sub = (k) => L.ring[(L.n - 1 - k + RING * 4) % RING];          // k = 0: the newest sub-block
    function addSub(ms) {
      L.ring[L.n % RING] = ms; L.n++;
      if (L.n < 4) return;
      const z = (sub(0) + sub(1) + sub(2) + sub(3)) / 4, lz = lufs(z);
      if (!(lz > -70)) return;
      const b = Math.min(BINS - 1, Math.floor((lz + 70) * 10));
      L.hN[b]++; L.hE[b] += z; L.blocks++; L.blockE += z;
    }
    L.push = function (ms, frames, sr) {
      if (sr) L.sr = sr;
      if (!(frames > 0)) return;
      const hop = Math.round(L.sr * 0.1);
      let left = frames;
      while (left > 0) {
        const take = Math.min(left, hop - L.accN);
        L.accE += ms * take; L.accN += take; left -= take;
        if (L.accN >= hop) { addSub(L.accE / L.accN); L.accE = 0; L.accN = 0; }
      }
      L.total += frames;
    };
    const meanLast = (k) => {
      const have = Math.min(L.n, RING);
      if (have < k) return k > 4 && have >= 4 ? meanLast(have) : -Infinity;
      let s = 0; for (let i = 0; i < k; i++) s += sub(i);
      return lufs(s / k);
    };
    L.momentary = () => meanLast(4);
    L.shortTerm = () => meanLast(30);
    L.integrated = function () {
      if (!L.blocks) return -Infinity;
      const rel = lufs(L.blockE / L.blocks) - 10;
      let n = 0, e = 0;
      for (let b = 0; b < BINS; b++) {
        if (!L.hN[b] || -70 + (b + 0.5) / 10 <= rel) continue;
        n += L.hN[b]; e += L.hE[b];
      }
      return n ? lufs(e / n) : -Infinity;
    };
    L.longTerm = function () {
      const have = Math.min(L.n, RING);
      const z = [];
      for (let i = 0; i + 3 < have; i++) { const v = (sub(i) + sub(i + 1) + sub(i + 2) + sub(i + 3)) / 4; if (lufs(v) > -70) z.push(v); }
      if (!z.length) return -Infinity;
      let s = 0; for (const v of z) s += v;
      const rel = lufs(s / z.length) - 10;
      let n = 0; s = 0;
      for (const v of z) if (lufs(v) > rel) { s += v; n++; }
      return n ? lufs(s / n) : -Infinity;
    };
    L.seconds = () => L.total / L.sr;
    L.reset = () => { L.n = 0; L.accE = 0; L.accN = 0; L.total = 0; L.hN.fill(0); L.hE.fill(0); L.blocks = 0; L.blockE = 0; };
    return L;
  }

  // ---- the controller ----------------------------------------------------------
  // opts: {engine: () => GFAudio engine or null, container: () => element for
  // the panel, button: () => the element that toggles it, storage: () =>
  // Storage (may throw), onOutputChange(mode), enableAudio(), onChange(C)
  // (after every applied change)}
  function createController(opts) {
    opts = opts || {};
    const C = { opts, autoGainDb: 0, open: false, panel: null, selected: "weapons", lastSent: 0, saved: 0, saveFails: 0,
                loud: createLoudness(48000), prog: createLoudness(48000), lastEngine: null, ui: null, loudAcc: 0, uiAcc: 0 };
    C.settings = store.load(opts.storage) || preset("Default");
    const engine = () => { try { return opts.engine ? opts.engine() : null; } catch (e) { return null; } };
    C.resolved = () => resolve(C.settings, { autoGainDb: C.autoGainDb });
    C.apply = function () {
      const E = engine();
      if (E && E.mix && E.mix.apply) E.mix.apply(C.resolved());
      if (C.ui) C.ui.sync();
      if (opts.onChange) { try { opts.onChange(C); } catch (e) { /* the host's problem, not the mix's */ } }
    };
    C.save = function () {
      const ok = store.save(C.settings, opts.storage);
      if (ok) C.saved++; else C.saveFails++;
      return ok;
    };
    function touched() { C.settings.modified = true; }
    // the bus's current effective EQ / comp (AUTO profile or manual values)
    C.effective = function (id) {
      const b = C.settings.buses[id];
      return C.settings.automix && b.mode === "auto" ? styled(id, C.settings.style) : { eq: b.eq, comp: b.comp };
    };
    C.setBus = function (id, patch, opt) {
      const b = C.settings.buses[id];
      if (!b) return false;
      const eff = C.effective(id);
      if ((patch.eq || patch.comp) && b.mode === "auto") {
        // touching an AUTO bus's EQ or compressor takes it over: MANUAL starts
        // from exactly what AUTO was doing
        b.eq = Object.assign({}, eff.eq); b.comp = Object.assign({}, eff.comp); b.mode = "manual";
      }
      for (const k of Object.keys(patch)) {
        if (k === "eq" || k === "comp") Object.assign(b[k], patch[k]);
        else b[k] = patch[k];
      }
      touched();
      C.apply();
      if (!opt || opt.save !== false) C.save();
      return true;
    };
    C.setMaster = function (patch, opt) {
      Object.assign(C.settings.master, patch);
      touched(); C.apply();
      if (!opt || opt.save !== false) C.save();
    };
    C.set = function (key, value) {
      if (key === "output") {
        C.settings.output = value; touched(); C.save();
        if (opts.onOutputChange) opts.onOutputChange(value);
        C.apply();
        return;
      }
      C.settings[key] = value;
      touched(); C.apply(); C.save();
    };
    C.preset = function (name) {
      const out = C.settings.output;
      C.settings = preset(name);
      if (name !== "Headphones") C.settings.output = out;            // only the headphones preset picks an output
      C.apply(); C.save();
      const E = engine();
      if (E && E.playUi) try { E.playUi("confirm"); } catch (e) { /* ignore */ }
      if (opts.onOutputChange && C.settings.output !== out) opts.onOutputChange(C.settings.output);
      return C.settings;
    };
    C.reset = () => C.preset("Default");
    // The realtime automatic mix: loudness meters + the master loudness rider.
    // Called every frame; the work runs at 10 Hz (the engine's loudness taps
    // hold ~170 ms of audio, so nothing is missed) and the panel's readouts
    // refresh at 15 Hz while it is open. Returns nothing: C.status() is the
    // (heavier) full readout.
    //
    // The rider is feed-forward: it measures the program before the master
    // fader and before its own gain (E.loudProg), so it never undoes the
    // player's master volume and has no loop to ring. Its goal is
    // target - (gated loudness of the last 30 s), within +-6 dB, and never so
    // much gain that the last 3 s would come out more than 3 LU over the
    // target. It moves toward that goal with an 8 s time constant going up
    // and 1 s coming down, so a firefight after a quiet stretch is caught
    // within about a second.
    C.rider = { up: 8, down: 1, range: 6, headroom: 3 };
    C.tick = function (dt) {
      const E = engine();
      if (!E) return;
      if (E !== C.lastEngine) {
        C.lastEngine = E; C.loud = createLoudness(E.ctx.sampleRate); C.prog = createLoudness(E.ctx.sampleRate);
        C.loudAcc = 0; E.mix.apply(C.resolved());
        if (E.loud && E.loud.read) E.loud.read();
        if (E.loudProg && E.loudProg.read) E.loudProg.read();
        return;
      }
      C.loudAcc += dt || 0;
      if (C.loudAcc >= 0.1) {
        const span = C.loudAcc;
        C.loudAcc = 0;
        if (E.loud && E.loud.read) { const r = E.loud.read(); C.loud.push(r.ms, r.frames, E.ctx.sampleRate); }
        if (E.loudProg && E.loudProg.read) { const r = E.loudProg.read(); C.prog.push(r.ms, r.frames, E.ctx.sampleRate); }
        C.ride(E, span);
      }
      if (C.open && C.ui) {
        C.uiAcc += dt || 0;
        if (C.uiAcc >= 1 / 15) { C.uiAcc = 0; C.ui.frame(); }
      }
    };
    C.ride = function (E, span) {
      const s = C.settings, R = C.rider;
      if (s.automix && s.master.mode === "auto" && !E.muted) {
        const lt = C.prog.longTerm(), st = C.prog.shortTerm();
        if (!isFinite(lt) || C.prog.seconds() < 3) return;
        let want = clamp(s.loudnessTarget - lt, -R.range, R.range);
        if (isFinite(st)) want = Math.min(want, s.loudnessTarget + R.headroom - st);
        want = clamp(want, -R.range, R.range);
        const tau = want < C.autoGainDb ? R.down : R.up;
        C.autoGainDb += (want - C.autoGainDb) * (1 - Math.exp(-span / tau));
        if (Math.abs(C.autoGainDb - C.lastSent) > 0.05) { E.mix.setAutoGain("master", C.autoGainDb); C.lastSent = C.autoGainDb; }
      } else if (C.autoGainDb !== 0 || C.lastSent !== 0) {
        C.autoGainDb = 0; C.lastSent = 0; E.mix.setAutoGain("master", 0);
      }
    };
    // any bus soloed / muted (shown on the mixer button while it is closed)
    C.alerts = function () {
      const B = C.settings.buses;
      return { solo: BUS_IDS.some((id) => B[id].solo), mute: BUS_IDS.some((id) => B[id].mute) || !!C.settings.master.mute };
    };
    C.status = function () {
      const E = engine();
      const st = E && E.mix && E.mix.status ? E.mix.status() : null;
      return { engine: !!E, output: E ? E.output.id : null, outputNote: E ? E.output.note : "", height: E ? E.output.height : "",
               momentary: C.loud.momentary(), shortTerm: C.loud.shortTerm(), integrated: C.loud.integrated(), longTerm: C.loud.longTerm(),
               program: { shortTerm: C.prog.shortTerm(), longTerm: C.prog.longTerm() },
               target: C.settings.loudnessTarget, autoGainDb: C.autoGainDb, mix: st, settings: C.settings };
    };
    C.toggle = function (force) {
      const on = force === undefined ? !C.open : !!force;
      if (on) C.show(); else C.hide();
      return C.open;
    };
    C.show = function () {
      if (!C.ui) { C.ui = buildPanel(C); if (!C.ui) return false; }
      if (!engine() && opts.enableAudio) { try { opts.enableAudio(); } catch (e) { /* the panel works without sound */ } }
      C.open = true;
      C.ui.show();
      return true;
    };
    C.hide = function () { C.open = false; if (C.ui) C.ui.hide(); };
    C.isOpen = () => C.open;
    C.apply();
    return C;
  }

  // ---- the panel -----------------------------------------------------------------
  // Fader law: 0 dB at 3/4 travel, +6 dB at the top, 40 dB per decade of
  // travel below unity, OFF at the very bottom.
  const faderPos = (db) => (db === -Infinity || db <= -120 ? 0 : db <= 0 ? 0.75 * Math.pow(10, db / 40) : 0.75 + 0.25 * Math.min(6, db) / 6);
  const faderDb = (p) => (p <= 0.004 ? -Infinity : p <= 0.75 ? Math.max(-119, 40 * Math.log10(p / 0.75)) : Math.min(6, (p - 0.75) / 0.25 * 6));
  const fmtDb = (db, d) => (db === -Infinity || db <= -120 ? "OFF" : (db > 0 ? "+" : "") + db.toFixed(d === undefined ? 1 : d));
  const fmtL = (v) => (isFinite(v) ? v.toFixed(1) : "--");

  function buildPanel(C) {
    const doc = root.document;
    const host = C.opts.container ? C.opts.container() : (doc && doc.body);
    if (!doc || !host || typeof doc.createElement !== "function") return null;
    const make = (tag, cls, text, attrs) => {
      const e = doc.createElement(tag);
      if (cls) e.className = cls;
      if (text !== undefined) e.textContent = text;
      if (attrs) for (const k of Object.keys(attrs)) { if (e.setAttribute) e.setAttribute(k, attrs[k]); }
      return e;
    };
    const on = (e, ev, fn, o) => { if (e && e.addEventListener) e.addEventListener(ev, fn, o); };
    const P = make("div", "gfmix", undefined, { id: "mixer", role: "dialog", "aria-label": "Sound mixer", "aria-modal": "false" });
    P.style.display = "none";
    // keys typed in the panel stay in the panel (the game binds WASD etc. on
    // window). keyup is let through: the game's keyup only releases a held
    // key, and a key held down when the panel opened must still be released.
    on(P, "keydown", (e) => { if (e.key === "Escape") { C.hide(); const b = C.opts.button && C.opts.button(); if (b && b.focus) b.focus(); } e.stopPropagation(); });
    on(P, "pointerdown", (e) => e.stopPropagation());
    // a drag on a fader must not also turn the camera (the game reads
    // mousemove at the document); mouseup is left alone so a camera drag that
    // ends over the panel still ends
    for (const t of ["mousedown", "mousemove", "pointermove", "touchstart", "touchmove"]) on(P, t, (e) => e.stopPropagation(), { passive: true });
    on(P, "wheel", (e) => e.stopPropagation(), { passive: true });

    // ---- header ----
    const head = make("div", "gfmix-head");
    head.appendChild(make("b", "gfmix-title", "MIXER"));
    const outLbl = make("label", "gfmix-out", "output ");
    const outSel = make("select", "", undefined, { "aria-label": "output mode" });
    outLbl.appendChild(outSel);
    head.appendChild(outLbl);
    const autoBtn = make("button", "gfmix-automix", "AUTOMIX", { "aria-pressed": "true", title: "the mix handles itself: ducking, adaptive EQ, loudness; any bus can be switched to MANUAL" });
    head.appendChild(autoBtn);
    const presets = make("span", "gfmix-presets");
    const presetBtns = {};
    for (const n of PRESET_NAMES) {
      const b = make("button", "gfmix-preset", n, { "aria-pressed": "false" });
      on(b, "click", () => C.preset(n));
      presets.appendChild(b); presetBtns[n] = b;
    }
    head.appendChild(presets);
    const loudTxt = make("span", "gfmix-loud", "loudness --");
    head.appendChild(loudTxt);
    const closeBtn = make("button", "gfmix-close", "close", { "aria-label": "close the mixer" });
    on(closeBtn, "click", () => { C.hide(); const b = C.opts.button && C.opts.button(); if (b && b.focus) b.focus(); });
    head.appendChild(closeBtn);
    P.appendChild(head);
    const note = make("div", "gfmix-note", "");
    P.appendChild(note);

    const body = make("div", "gfmix-body");
    const stripsEl = make("div", "gfmix-strips", undefined, { role: "group", "aria-label": "channel strips" });
    const insp = make("div", "gfmix-insp", undefined, { role: "group", "aria-label": "selected strip: EQ and compressor" });
    body.appendChild(stripsEl); body.appendChild(insp);
    P.appendChild(body);
    host.appendChild(P);

    // ---- the fader widget: role=slider, pointer + keyboard ----
    function fader(label, get, set, dflt, commit) {
      const wrap = make("div", "gfmix-fader", undefined, { role: "slider", tabindex: "0", "aria-label": label + " fader", "aria-valuemin": "-120", "aria-valuemax": "6" });
      const track = make("div", "gfmix-track"), cap = make("div", "gfmix-cap");
      wrap.appendChild(track); wrap.appendChild(cap);
      const draw = () => {
        const db = get(), p = faderPos(db);
        cap.style.bottom = "calc(" + (p * 100).toFixed(2) + "% - 7px)";
        if (wrap.setAttribute) {
          wrap.setAttribute("aria-valuenow", String(db === -Infinity ? -120 : Math.round(db * 10) / 10));
          wrap.setAttribute("aria-valuetext", fmtDb(db) + (db === -Infinity ? "" : " dB"));
        }
      };
      const fromEvent = (e) => {
        const r = wrap.getBoundingClientRect();
        return clamp(1 - (e.clientY - r.top - 7) / Math.max(1, r.height - 14), 0, 1);
      };
      let dragging = false;
      on(wrap, "pointerdown", (e) => {
        dragging = true;
        if (wrap.setPointerCapture) try { wrap.setPointerCapture(e.pointerId); } catch (x) { /* ignore */ }
        set(faderDb(fromEvent(e)), false); draw(); e.preventDefault();
      });
      on(wrap, "pointermove", (e) => { if (dragging) { set(faderDb(fromEvent(e)), false); draw(); } });
      const end = () => { if (dragging) { dragging = false; commit(); } };
      on(wrap, "pointerup", end); on(wrap, "pointercancel", end);
      on(wrap, "dblclick", () => { set(dflt, true); draw(); });
      on(wrap, "keydown", (e) => {
        let db = get();
        const base = db === -Infinity ? -60 : db;
        if (e.key === "ArrowUp" || e.key === "ArrowRight") db = Math.min(6, base + 0.5);
        else if (e.key === "ArrowDown" || e.key === "ArrowLeft") db = db === -Infinity ? -Infinity : base - 0.5 < -60 ? -Infinity : base - 0.5;
        else if (e.key === "PageUp") db = Math.min(6, base + 3);
        else if (e.key === "PageDown") db = base - 3 < -60 ? -Infinity : base - 3;
        else if (e.key === "Home") db = 0;
        else if (e.key === "End") db = -Infinity;
        else return;
        e.preventDefault();
        set(db, true); draw();
      });
      draw();
      return { el: wrap, draw };
    }
    function slider(label, min, max, step, get, set, fmt) {
      const l = make("label", "gfmix-knob");
      const t = make("span", "gfmix-kl", label);
      const v = make("span", "gfmix-kv", "");
      const i = make("input", "", undefined, { type: "range", min: String(min), max: String(max), step: String(step), "aria-label": label });
      const draw = () => { const x = get(); i.value = String(x); v.textContent = fmt ? fmt(x) : String(x); };
      on(i, "input", () => { set(parseFloat(i.value), false); v.textContent = fmt ? fmt(get()) : String(get()); });
      on(i, "change", () => { set(parseFloat(i.value), true); });
      l.appendChild(t); l.appendChild(i); l.appendChild(v);
      draw();
      return { el: l, draw };
    }
    const toggleBtn = (text, cls, title, get, act) => {
      const b = make("button", cls, text, { "aria-pressed": "false", title });
      on(b, "click", act);
      return { el: b, draw: () => { const v = !!get(); b.classList.toggle("on", v); if (b.setAttribute) b.setAttribute("aria-pressed", v ? "true" : "false"); } };
    };

    // ---- strips ----
    const strips = {};
    const S = () => C.settings;
    for (const meta of BUSES) {
      const id = meta.id;
      const st = make("div", "gfmix-strip", undefined, { "data-bus": id, role: "group", "aria-label": meta.label + " strip" });
      st.style.setProperty && st.style.setProperty("--bus", meta.color);
      const name = make("button", "gfmix-name", meta.label, { "aria-pressed": "false", title: "show " + meta.label + " EQ and compressor" });
      on(name, "click", () => { C.selected = id; ui.sync(); });
      st.appendChild(name);
      const mode = toggleBtn("AUTO", "gfmix-mode", "AUTO: the automatic mix runs this bus (ducking, adaptive EQ, dynamics). MANUAL: your EQ and compressor settings win.",
        () => S().buses[id].mode === "auto", () => { C.setBus(id, { mode: S().buses[id].mode === "auto" ? "manual" : "auto" }); });
      st.appendChild(mode.el);
      const ro = make("div", "gfmix-ro", "-");
      st.appendChild(ro);
      const sendK = meta.send ? slider("send", -60, 0, 1, () => { const v = S().buses[id].sendDb; return v === -Infinity ? -60 : v; },
        (v, commit) => { C.setBus(id, { sendDb: v <= -60 ? -Infinity : v }, { save: commit }); }, (v) => (v <= -60 ? "off" : v.toFixed(0))) : null;
      if (sendK) st.appendChild(sendK.el);
      const panK = meta.pan ? slider("pan", -1, 1, 0.01, () => S().buses[id].pan, (v, commit) => C.setBus(id, { pan: v }, { save: commit }),
        (v) => (Math.abs(v) < 0.005 ? "C" : (v < 0 ? "L" : "R") + Math.round(Math.abs(v) * 100))) : null;
      if (panK) st.appendChild(panK.el);
      const fm = make("div", "gfmix-fm");
      const meter = make("canvas", "gfmix-meter", undefined, { width: "16", height: "150", "aria-hidden": "true" });
      const fd = fader(meta.label, () => S().buses[id].faderDb, (db, commit) => C.setBus(id, { faderDb: db }, { save: commit }), FLAT_DB[id], () => C.save());
      fm.appendChild(meter); fm.appendChild(fd.el);
      st.appendChild(fm);
      const dbTxt = make("div", "gfmix-db", "");
      st.appendChild(dbTxt);
      const ms = make("div", "gfmix-ms");
      const mute = toggleBtn("M", "gfmix-m", "mute " + meta.label, () => S().buses[id].mute, () => C.setBus(id, { mute: !S().buses[id].mute }));
      const solo = toggleBtn("S", "gfmix-s", "solo " + meta.label + (meta.safe ? " (solo-safe return: stays on for soloed sources)" : ""), () => S().buses[id].solo, () => C.setBus(id, { solo: !S().buses[id].solo }));
      ms.appendChild(mute.el); ms.appendChild(solo.el);
      st.appendChild(ms);
      stripsEl.appendChild(st);
      strips[id] = { st, name, mode, ro, sendK, panK, fd, meter, dbTxt, mute, solo, peakHold: -120, holdT: 0 };
    }
    // master strip
    const mst = make("div", "gfmix-strip gfmix-master", undefined, { role: "group", "aria-label": "MASTER strip" });
    mst.appendChild(make("div", "gfmix-name", "MASTER"));
    const mAuto = toggleBtn("AUTO", "gfmix-mode", "AUTO: the master rides toward the loudness target", () => S().master.mode === "auto", () => C.setMaster({ mode: S().master.mode === "auto" ? "manual" : "auto" }));
    mst.appendChild(mAuto.el);
    const mRo = make("div", "gfmix-ro", "-");
    mst.appendChild(mRo);
    const ceilK = slider("ceiling", -12, 0, 0.5, () => S().ceilingDb, (v, commit) => { C.settings.ceilingDb = v; C.settings.modified = true; C.apply(); if (commit) C.save(); }, (v) => v.toFixed(1));
    mst.appendChild(ceilK.el);
    const tgtK = slider("target", -36, -12, 1, () => S().loudnessTarget, (v, commit) => { C.settings.loudnessTarget = v; C.settings.modified = true; if (commit) C.save(); }, (v) => v.toFixed(0) + " LUFS");
    mst.appendChild(tgtK.el);
    const mfm = make("div", "gfmix-fm");
    const mMeter = make("canvas", "gfmix-meter", undefined, { width: "16", height: "150", "aria-hidden": "true" });
    const mfd = fader("MASTER", () => S().master.faderDb, (db, commit) => C.setMaster({ faderDb: db }, { save: commit }), 0, () => C.save());
    mfm.appendChild(mMeter); mfm.appendChild(mfd.el);
    mst.appendChild(mfm);
    const mDb = make("div", "gfmix-db", "");
    mst.appendChild(mDb);
    const mMute = toggleBtn("M", "gfmix-m", "mute everything", () => S().master.mute, () => C.setMaster({ mute: !S().master.mute }));
    const mms = make("div", "gfmix-ms"); mms.appendChild(mMute.el);
    mst.appendChild(mms);
    stripsEl.appendChild(mst);

    // ---- inspector (selected strip: EQ + compressor + what AUTO is doing) ----
    const iTitle = make("div", "gfmix-ititle", "");
    const iMode = make("div", "gfmix-imode", "");
    const eqCv = make("canvas", "gfmix-eqcv", undefined, { width: "300", height: "90", "aria-hidden": "true" });
    insp.appendChild(iTitle); insp.appendChild(iMode); insp.appendChild(eqCv);
    const eqBox = make("div", "gfmix-sect", undefined, { role: "group", "aria-label": "3-band EQ" });
    eqBox.appendChild(make("div", "gfmix-sh", "EQ"));
    const compBox = make("div", "gfmix-sect", undefined, { role: "group", "aria-label": "compressor" });
    compBox.appendChild(make("div", "gfmix-sh", "COMPRESSOR"));
    insp.appendChild(eqBox); insp.appendChild(compBox);
    const autoBox = make("div", "gfmix-autobox", "");
    insp.appendChild(autoBox);
    const eff = (k) => C.effective(C.selected)[k];
    const hz = (v) => (v >= 1000 ? (v / 1000).toFixed(v >= 10000 ? 0 : 1) + "k" : Math.round(v) + "");
    const sgn = (v) => (v > 0 ? "+" : "") + v.toFixed(1);
    const eqK = [
      slider("low Hz", 20, 1000, 1, () => eff("eq").lowHz, (v, c) => C.setBus(C.selected, { eq: { lowHz: v } }, { save: c }), hz),
      slider("low dB", -24, 24, 0.5, () => eff("eq").lowDb, (v, c) => C.setBus(C.selected, { eq: { lowDb: v } }, { save: c }), sgn),
      slider("mid Hz", 100, 12000, 10, () => eff("eq").midHz, (v, c) => C.setBus(C.selected, { eq: { midHz: v } }, { save: c }), hz),
      slider("mid dB", -24, 24, 0.5, () => eff("eq").midDb, (v, c) => C.setBus(C.selected, { eq: { midDb: v } }, { save: c }), sgn),
      slider("mid Q", 0.1, 10, 0.1, () => eff("eq").midQ, (v, c) => C.setBus(C.selected, { eq: { midQ: v } }, { save: c }), (v) => v.toFixed(1)),
      slider("high Hz", 1000, 18000, 50, () => eff("eq").highHz, (v, c) => C.setBus(C.selected, { eq: { highHz: v } }, { save: c }), hz),
      slider("high dB", -24, 24, 0.5, () => eff("eq").highDb, (v, c) => C.setBus(C.selected, { eq: { highDb: v } }, { save: c }), sgn),
    ];
    eqK.forEach((k) => eqBox.appendChild(k.el));
    const compK = [
      slider("threshold", -60, 0, 0.5, () => eff("comp").threshold, (v, c) => C.setBus(C.selected, { comp: { threshold: v } }, { save: c }), (v) => v.toFixed(1)),
      slider("ratio", 1, 20, 0.1, () => eff("comp").ratio, (v, c) => C.setBus(C.selected, { comp: { ratio: v } }, { save: c }), (v) => v.toFixed(1) + ":1"),
      slider("attack ms", 0, 200, 0.5, () => eff("comp").attack * 1000, (v, c) => C.setBus(C.selected, { comp: { attack: v / 1000 } }, { save: c }), (v) => v.toFixed(1)),
      slider("release ms", 10, 1000, 5, () => eff("comp").release * 1000, (v, c) => C.setBus(C.selected, { comp: { release: v / 1000 } }, { save: c }), (v) => v.toFixed(0)),
      slider("knee dB", 0, 40, 0.5, () => eff("comp").knee, (v, c) => C.setBus(C.selected, { comp: { knee: v } }, { save: c }), (v) => v.toFixed(1)),
      slider("makeup dB", -24, 24, 0.5, () => eff("comp").makeup, (v, c) => C.setBus(C.selected, { comp: { makeup: v } }, { save: c }), sgn),
    ];
    compK.forEach((k) => compBox.appendChild(k.el));

    on(autoBtn, "click", () => C.set("automix", !S().automix));
    on(outSel, "change", () => C.set("output", outSel.value));

    function fillOutputs() {
      const G = root.GFAudio, E = C.opts.engine ? C.opts.engine() : null;
      const max = E ? E.ctx.destination.maxChannelCount : 2;
      while (outSel.firstChild) outSel.removeChild(outSel.firstChild);
      const autoTo = G ? G.resolveOutput("auto", max).id : "headphones";
      const opt = (v, t, dis) => { const o = make("option", "", t, { value: v }); if (dis) o.disabled = true; outSel.appendChild(o); };
      opt("auto", "auto (" + autoTo + ")");
      for (const id of (G ? G.OUTPUT_IDS : ["headphones", "stereo"])) {
        const L = G.LAYOUTS[id];
        opt(id, L.label + (L.channels > max ? " - needs " + L.channels + " ch (device: " + max + ")" : ""), L.channels > max);
      }
      outSel.value = S().output;
    }

    // ---- meter drawing ----
    const meterTo = (db) => clamp((db + 60) / 66, 0, 1);
    function drawMeter(cv, peakDb, rmsDb, holdDb, gr) {
      const g = cv.getContext && cv.getContext("2d");
      if (!g) return;
      const w = cv.width, h = cv.height;
      g.fillStyle = "#06090d"; g.fillRect(0, 0, w, h);
      const rm = meterTo(rmsDb) * h, pk = meterTo(peakDb) * h;
      g.fillStyle = "#1f6f46"; g.fillRect(1, h - pk, w - 2, pk);
      g.fillStyle = peakDb > -1 ? "#ff2b3d" : peakDb > -9 ? "#ffb347" : "#37ff8b"; g.fillRect(3, h - rm, w - 6, rm);
      g.fillStyle = "#e8f4ff"; g.fillRect(0, h - meterTo(holdDb) * h, w, 1);
      if (gr < -0.05) { g.fillStyle = "#46d9ff"; g.fillRect(w - 3, 0, 3, Math.min(h, -gr / 24 * h)); }
      g.fillStyle = "#2a3646"; g.fillRect(0, h - meterTo(0) * h, w, 1);
    }
    function drawEq() {
      const g = eqCv.getContext && eqCv.getContext("2d");
      if (!g) return;
      const w = eqCv.width, h = eqCv.height;
      g.fillStyle = "#06090d"; g.fillRect(0, 0, w, h);
      g.strokeStyle = "#1b2532"; g.beginPath(); g.moveTo(0, h / 2); g.lineTo(w, h / 2); g.stroke();
      const E = C.opts.engine ? C.opts.engine() : null;
      const B = E && E.bus && E.bus[C.selected];
      if (!B || !B.eqLow || !B.eqLow.getFrequencyResponse) return;
      const n = w, f = new Float32Array(n), mag = new Float32Array(n), ph = new Float32Array(n), tot = new Float32Array(n);
      for (let i = 0; i < n; i++) f[i] = 20 * Math.pow(1000, i / (n - 1));
      for (const node of [B.eqLow, B.eqMid, B.eqHigh, B.autoEq, B.autoHi]) {
        node.getFrequencyResponse(f, mag, ph);
        for (let i = 0; i < n; i++) tot[i] += 20 * Math.log10(Math.max(1e-6, mag[i]));
      }
      g.strokeStyle = "#37ff8b"; g.beginPath();
      for (let i = 0; i < n; i++) { const y = h / 2 - clamp(tot[i], -18, 18) / 18 * (h / 2 - 2); if (i) g.lineTo(i, y); else g.moveTo(i, y); }
      g.stroke();
    }

    const ui = {
      el: P,
      show() { fillOutputs(); ui.sync(); P.style.display = "flex"; if (closeBtn.focus) closeBtn.focus(); },
      hide() { P.style.display = "none"; },
      // settings -> controls
      sync() {
        const s = S();
        autoBtn.textContent = s.automix ? "AUTOMIX ON" : "AUTOMIX OFF";
        autoBtn.classList.toggle("on", s.automix);
        if (autoBtn.setAttribute) autoBtn.setAttribute("aria-pressed", s.automix ? "true" : "false");
        for (const n of PRESET_NAMES) { const on_ = s.preset === n && !s.modified; presetBtns[n].classList.toggle("on", on_); if (presetBtns[n].setAttribute) presetBtns[n].setAttribute("aria-pressed", on_ ? "true" : "false"); }
        for (const id of BUS_IDS) {
          const x = strips[id], b = s.buses[id];
          x.mode.draw(); x.mode.el.textContent = !s.automix ? "MANUAL*" : b.mode === "auto" ? "AUTO" : "MANUAL";
          if (BUS[id].kind === "lfe") { x.mode.el.disabled = true; }
          x.fd.draw(); x.mute.draw(); x.solo.draw();
          if (x.sendK) x.sendK.draw();
          if (x.panK) x.panK.draw();
          x.dbTxt.textContent = fmtDb(b.faderDb) + (b.faderDb === -Infinity ? "" : " dB");
          x.st.classList.toggle("sel", C.selected === id);
          if (x.name.setAttribute) x.name.setAttribute("aria-pressed", C.selected === id ? "true" : "false");
        }
        mAuto.draw(); mAuto.el.textContent = s.master.mode === "auto" && s.automix ? "AUTO" : "MANUAL";
        mfd.draw(); mMute.draw(); ceilK.draw(); tgtK.draw();
        mDb.textContent = fmtDb(s.master.faderDb) + (s.master.faderDb === -Infinity ? "" : " dB");
        const meta = BUS[C.selected], b = s.buses[C.selected];
        iTitle.textContent = meta.label;
        const auto = s.automix && b.mode === "auto";
        iMode.textContent = !meta.eq ? "the LFE bus: 25-80 Hz, its level follows every source bus" : auto
          ? "AUTO - the automatic mix runs this EQ and compressor (" + s.style + " style). Touch any control to take it over."
          : "MANUAL - your settings";
        eqBox.style.display = meta.eq ? "" : "none"; compBox.style.display = meta.comp ? "" : "none";
        eqK.forEach((k) => k.draw()); compK.forEach((k) => k.draw());
        const E = C.opts.engine ? C.opts.engine() : null;
        note.textContent = !E ? "sound is off - the settings still save; press the sound button or click the game to start audio"
          : (E.output.note ? E.output.note + ". " : "") + "3D: " + E.output.layout.label + " - " + E.output.height + ".";
        if (outSel.value !== s.output) outSel.value = s.output;
        drawEq();
      },
      // live readouts, every frame while open
      frame() {
        const st = C.status(), m = st.mix;
        loudTxt.textContent = "M " + fmtL(st.momentary) + "  S " + fmtL(st.shortTerm) + "  I " + fmtL(st.integrated) + " LUFS  target " + st.target;
        if (!m) return;
        for (const id of BUS_IDS) {
          const x = strips[id], b = m.buses[id];
          if (!b) continue;
          if (b.peakDb > x.peakHold || x.holdT <= 0) { x.peakHold = b.peakDb; x.holdT = 60; } else x.holdT--;
          drawMeter(x.meter, b.peakDb, b.rmsDb, x.peakHold, b.grDb);
          const bits = [];
          if (b.duckDb < -0.1) bits.push("duck " + b.duckDb.toFixed(1));
          if (b.autoEqDb < -0.1) bits.push("eq " + b.autoEqDb.toFixed(1));
          if (b.autoHiDb < -0.1) bits.push("hi " + b.autoHiDb.toFixed(1));
          if (b.grDb < -0.1) bits.push("gr " + b.grDb.toFixed(1));
          x.ro.textContent = bits.length ? bits.join(" ") : (b.dryOn ? "-" : "off");
        }
        drawMeter(mMeter, m.master.peakDb, m.master.rmsDb, m.master.peakDb, m.master.limiterDb);
        mRo.textContent = "lim " + m.master.limiterDb.toFixed(1) + " auto " + (st.autoGainDb >= 0 ? "+" : "") + st.autoGainDb.toFixed(1);
        const sel = m.buses[C.selected];
        autoBox.textContent = sel ? "now: duck " + sel.duckDb.toFixed(1) + " dB, low-mid carve " + sel.autoEqDb.toFixed(1) + " dB, harshness " + sel.autoHiDb.toFixed(1) +
          " dB, compressor " + sel.grDb.toFixed(1) + " dB | objects " + m.objects.live + " (HRTF " + m.objects.hrtf + ")" : "";
      },
      strips,
    };
    return ui;
  }

  root.GFMixer = { KEY, VERSION, BUSES, BUS_IDS, AUTO_PROFILES, PRESETS, PRESET_NAMES, FLAT_DB, defaults, preset, sanitize, resolve, styled,
                   toJSON, fromJSON, store, createLoudness, createController, faderPos, faderDb };
})(typeof window !== "undefined" ? window : globalThis);
