/* ===========================================================================
   viewer/shared/gridfall_belief.js - the Grid's Bayesian belief map, in the
   browser (gate 27)

   A JavaScript port of src/ai/bayesian_ace_evaluator.hpp, injected into the
   GridEd Studio by scripts/pack_viewer.py. The studio's live guards use it to
   decide where to hunt when they cannot see Kira: every sighting, gunshot,
   noise, body and "nothing here" sweep is evidence about a 2 m cell, weighted
   by how much the source is trusted, and each Grid tick revises every cell
   with the alpha law

       log q' = alpha * (log q + log b) + c,   clamped to [-10, 10]

   which here is q' = idle_alpha * q + sum(alpha_tier * ln LR) (see the C++
   header for why the tier trust weights the evidence, not the prior).

   It is the same maths as the engine, bit for bit: every operation is rounded
   to float32 with Math.fround in the order the C++ evaluates it (no fused
   multiply-add there either), and the clamp uses the MAXPS/MINPS rule, so a
   NaN clamps to -10. tools/ci/check_belief_js.js runs this file's copy of the
   kernel probe (256 000 awkward hypotheses) and of the scripted grid scenario
   and requires the digests the C++ builds print.
   =========================================================================== */
(function (root) {
  "use strict";
  const f = Math.fround;

  // ---- evidence tiers (ai::EvidenceTier) and their trust exponents ---------
  const TIER = { None: 0, Anecdotal: 1, Pseudo: 2, Empirical: 3 };
  const ALPHA = { 1: f(0.10), 2: f(0.50), 3: f(0.95) };
  const tierAlpha = (t) => ALPHA[t] || 0;

  // ---- log-odds thresholds, as the float literals the C++ uses -------------
  const NEUTRAL = 0;
  const SUSPECT = f(1.3862944);   // P = 0.80, ln 4: dispatch a patrol
  const LOCK = f(2.9444390);      // P = 0.95, ln 19: GRID ATU lock
  const MIN = -10, MAX = 10;
  const LR9 = f(2.1972246), LR3 = f(1.0986123);

  // MAXPS/MINPS selection: the SECOND operand wins on NaN or equal zeros
  function clamp(v) { const m = v > MIN ? v : MIN; return m < MAX ? m : MAX; }

  // One hypothesis: two float roundings, never fused, then the clamp.
  function update(q, b, alpha, c) {
    const sum = f(q + b);
    const prod = f(alpha * sum);
    return clamp(f(prod + (c === undefined ? 0 : c)));   // not "c || 0": NaN and -0 must pass through
  }
  const lockMask = (q) => (q >= LOCK ? 0xFFFFFFFF : 0);

  // gang diversion steering: clamp(0.25 q - 0.10 noise, +-2.5)
  function steer(q, noise) {
    const raw = f(f(q * 0.25) - f(noise * ALPHA[1]));
    const lo = raw > -2.5 ? raw : -2.5;
    return lo < 2.5 ? lo : 2.5;
  }

  // ---- tuning (content/data/gameplay.cfg "belief.*") ------------------------
  const DEFAULT_TUNING = Object.freeze({
    cell_m: 2.0, idle_alpha: f(0.99942),
    lr_sight: LR9, lr_gunshot: LR9, lr_noise: LR3, lr_body: LR3, lr_report: LR9, lr_clear: f(-0.4054651),
  });

  const MAX_CELLS = 4096, TOP = 8;

  // ---- the grid (ai::BeliefGrid) -------------------------------------------
  class Grid {
    constructor() { this.cells = 0; }

    init(minX, maxX, minZ, maxZ, tuning) {
      const t = Object.assign({}, DEFAULT_TUNING, tuning || {});
      for (const k of Object.keys(t)) t[k] = f(t[k]);
      if (!(t.cell_m > f(0.05))) t.cell_m = 2;
      if (!(t.idle_alpha >= 0.5)) t.idle_alpha = 0.5;
      if (t.idle_alpha > 1) t.idle_alpha = 1;
      minX = f(minX); maxX = f(maxX); minZ = f(minZ); maxZ = f(maxZ);
      const w = maxX > minX ? f(maxX - minX) : 1, d = maxZ > minZ ? f(maxZ - minZ) : 1;
      let cell = t.cell_m, cols = 1, rows = 1;
      for (let guard = 0; guard < 64; ++guard) {
        cols = Math.trunc(f(w / cell)) + 1;
        rows = Math.trunc(f(d / cell)) + 1;
        if (cols * rows <= MAX_CELLS) break;
        cell = f(cell * 1.25);
      }
      this.tune = t;
      this.x0 = minX; this.z0 = minZ; this.cellM = cell; this.invCell = f(1 / cell);
      this.cols = cols; this.rows = rows; this.cells = cols * rows;
      this.q = new Float32Array(this.cells);       // log q per cell
      this.lock = new Uint8Array(this.cells);      // threshold_passed != 0
      this.acc = new Float32Array(this.cells);     // tier-weighted evidence since the last revision
      this.updates = 0; this.pending = 0;
      return this;
    }

    ready() { return this.cells !== 0; }

    cellOf(x, z) {
      let fx = f(f(f(x) - this.x0) * this.invCell), fz = f(f(f(z) - this.z0) * this.invCell);
      fx = fx > 0 ? fx : 0;                        // NaN lands on the edge, never out of range
      fz = fz > 0 ? fz : 0;
      let cx = fx < this.cols ? Math.trunc(fx) : this.cols - 1;
      let cz = fz < this.rows ? Math.trunc(fz) : this.rows - 1;
      if (cx >= this.cols) cx = this.cols - 1;
      if (cz >= this.rows) cz = this.rows - 1;
      return cz * this.cols + cx;
    }

    cellCentre(i) {
      return [f(this.x0 + f(f((i % this.cols) + 0.5) * this.cellM)),
              f(this.z0 + f(f(Math.floor(i / this.cols) + 0.5) * this.cellM))];
    }

    logOdds(i) { return i >= 0 && i < this.cells ? this.q[i] : 0; }
    logOddsAt(x, z) { return this.ready() ? this.q[this.cellOf(x, z)] : 0; }

    // log_lr: natural log of the likelihood ratio; weight: share of a Grid tick
    observe(x, z, logLr, tier, weight) {
      if (!this.ready() || !tier) return;
      const v = f(tierAlpha(tier) * f(f(logLr) * f(weight === undefined ? 1 : weight)));
      if (!(v === v)) return;                      // NaN evidence is no evidence
      const i = this.cellOf(x, z);
      this.acc[i] = f(this.acc[i] + v);
      ++this.pending;
    }

    step(gridTicks) {
      if (!this.ready() || !(gridTicks > 0)) return;
      const a = this.tune.idle_alpha, inv = f(1 / a), q = this.q, acc = this.acc, lock = this.lock;
      for (let k = 0; k < gridTicks; ++k) {
        for (let i = 0; i < this.cells; ++i) {
          const b = k === 0 ? f(acc[i] * inv) : 0;
          const post = update(q[i], b, a, 0);
          q[i] = post;
          lock[i] = post >= LOCK ? 1 : 0;
        }
        ++this.updates;
      }
      acc.fill(0);
      this.pending = 0;
    }

    summary(kx, kz) {
      const s = { updates: this.updates, cells: this.cells, suspect: 0, locked: 0, kira: 0, top: [] };
      if (!this.ready()) return s;
      s.kira = this.logOddsAt(kx, kz);
      for (let i = 0; i < this.cells; ++i) {
        const q = this.q[i];
        if (q >= SUSPECT) s.suspect++;
        if (this.lock[i]) s.locked++;
        if (!(q > 0)) continue;
        let at = s.top.length;
        while (at > 0 && s.top[at - 1][2] < q) --at;
        if (at >= TOP) continue;
        const c = this.cellCentre(i);
        s.top.splice(at, 0, [c[0], c[1], q, i]);
        if (s.top.length > TOP) s.top.length = TOP;
      }
      return s;
    }

    // The engine's belief hash (core::Hasher: FNV-1a 64 + fmix64), as hex.
    hash() {
      const h = fnv();
      h.u32(this.cells); h.u32(this.updates);
      const bits = new Uint32Array(this.q.buffer);
      for (let i = 0; i < this.cells; ++i) { h.u32(bits[i]); h.u32(this.lock[i] ? 0xFFFFFFFF : 0); }
      return h.value();
    }
  }

  // ---- 64-bit FNV-1a (BigInt; only gates and the dev console call it) ------
  const M64 = (1n << 64n) - 1n;
  function fnv() {
    let h = 0xcbf29ce484222325n;
    const byte = (b) => { h ^= BigInt(b & 255); h = (h * 0x100000001b3n) & M64; };
    return {
      u32(v) { v >>>= 0; byte(v); byte(v >>> 8); byte(v >>> 16); byte(v >>> 24); },
      raw() { return h; },
      value() {
        let x = h;
        x ^= x >> 33n; x = (x * 0xff51afd7ed558ccdn) & M64;
        x ^= x >> 33n; x = (x * 0xc4ceb9fe1a85ec53n) & M64;
        x ^= x >> 33n;
        return x.toString(16).padStart(16, "0");
      },
    };
  }

  // ---- the gate's mirrors of tools/ci/belief_kernel_probe.cpp ----------------
  function rng(seed) {
    let s = seed;
    return () => {
      s ^= s >> 12n; s ^= (s << 25n) & M64; s ^= s >> 27n;
      return Number(((s * 0x2545F4914F6CDD1Dn) & M64) >> 32n);
    };
  }
  const F32 = new Float32Array(1), U32 = new Uint32Array(F32.buffer);
  const bits = (u) => { U32[0] = u >>> 0; return F32[0]; };
  const bitsOf = (x) => { F32[0] = x; return U32[0]; };

  function kernelProbe() {
    const next = rng(0x9E3779B97F4A7C15n);
    const special = [0x00000000, 0x80000000, 0x7F800000, 0xFF800000, 0x7FC00000, 0xFFC00001, 0x7F800001,
      0x00000001, 0x807FFFFF, 0x41200000, 0xC1200000, 0x403C7192, 0x403C7191, 0x403C7193, 0x3FB17218,
      0x7F7FFFFF, 0xFF7FFFFF];
    const inv24 = f(1 / 16777216);
    const awkward = () => {
      const r = next();
      switch (r & 7) {
        case 0: return bits(special[(r >>> 3) % special.length]);
        case 1: return bits(next());
        default: { const u = f((next() >>> 8) * inv24); return f(f(u - 0.5) * 48); }
      }
    };
    const awkwardAlpha = () => {
      const r = next() & 7;
      if (r === 0) return ALPHA[3];
      if (r === 1) return ALPHA[2];
      if (r === 2) return ALPHA[1];
      if (r === 3) return f(0.99942);
      return awkward();
    };
    // the digest is plain FNV-1a over (bits, mask) pairs; 32-bit halves keep it quick
    let hi = 0xcbf29ce4 >>> 0, lo = 0x84222325 >>> 0, locked = 0;
    const eat = (b) => {
      lo = (lo ^ b) >>> 0;
      // (hi:lo) * 0x100000001b3 mod 2^64 = (hi:lo) * 0x1b3 + (lo << 40);
      // lo * 0x1b3 < 2^41, exact in a double
      const t = lo * 0x1b3;
      hi = (Math.imul(hi, 0x1b3) + Math.floor(t / 4294967296) + (lo << 8)) >>> 0;
      lo = t >>> 0;
    };
    const word = (w) => { eat(w & 255); eat((w >>> 8) & 255); eat((w >>> 16) & 255); eat(w >>> 24); };
    for (let round = 0; round < 2000; ++round) {
      for (let i = 0; i < 128; ++i) {
        const q = awkward(), b = awkward(), a = awkwardAlpha();
        const c = (next() & 3) ? 0 : awkward();
        next();                                    // threshold_passed is overwritten by the kernel
        const post = update(f(q), f(b), f(a), f(c));
        const m = lockMask(post);
        word(bitsOf(post)); word(m);
        if (m) locked++;
      }
    }
    const digest = hi.toString(16).padStart(8, "0") + lo.toString(16).padStart(8, "0");
    return { hypotheses: 256000, locked, digest };
  }

  function scenario() {
    const next = rng(0xD1B54A32D192ED03n);
    const g = new Grid().init(-40, 40, -30, 30);
    const t = g.tune;
    let kx = 6, kz = -4;
    const inv63 = f(1 / 63), c005 = f(0.05), c004 = f(0.04);
    for (let tick = 0; tick < 900; ++tick) {
      const r = next();
      kx = f(kx + f(f((r & 15) - 7.5) * c005));
      kz = f(kz + f(f(((r >>> 4) & 15) - 7.5) * c005));
      const n = (r >>> 8) & 3;
      for (let e = 0; e < n; ++e) {
        const q = next();
        let x = f(kx + f(f((q & 255) - 127.5) * c004));
        let z = f(kz + f(f(((q >>> 8) & 255) - 127.5) * c004));
        const sel = q >>> 16;
        if (sel % 61 === 0) x = NaN;
        if (sel % 67 === 0) z = -Infinity;
        if (sel % 71 === 0) x = 1.0e6;
        const conf = f(((q >>> 22) & 63) * inv63);
        const weight = ((q >>> 28) & 1) ? 1 : f(0.2);
        switch ((q >>> 29) & 7) {
          case 0: g.observe(x, z, f(t.lr_sight * conf), TIER.Empirical, weight); break;
          case 1: g.observe(x, z, t.lr_gunshot, TIER.Empirical, weight); break;
          case 2: g.observe(x, z, f(t.lr_noise * conf), TIER.Pseudo, weight); break;
          case 3: g.observe(x, z, t.lr_body, TIER.Pseudo, weight); break;
          case 4: g.observe(-x, -z, t.lr_report, TIER.Anecdotal, weight); break;
          case 5: g.observe(f(x + 9), z, t.lr_clear, TIER.Empirical, weight); break;
          case 6: g.observe(x, z, NaN, TIER.Empirical, weight); break;
          default: g.observe(x, z, t.lr_sight, TIER.None, weight); break;
        }
      }
      const sel = (r >>> 10) >>> 0;
      g.step(sel % 13 === 0 ? 0 : (sel % 17 === 0 ? 2 : 1));
    }
    const s = g.summary(kx, kz);
    return { updates: s.updates, locked: s.locked, suspect: s.suspect, hash: g.hash() };
  }

  root.GFBelief = {
    TIER, ALPHA, NEUTRAL, SUSPECT, LOCK, MIN, MAX, LR9, LR3, DEFAULT_TUNING,
    clamp, update, lockMask, steer, tierAlpha, Grid, kernelProbe, scenario,
  };
})(typeof window !== "undefined" ? window : globalThis);
