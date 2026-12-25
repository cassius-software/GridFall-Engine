/* ===========================================================================
   viewer/shared/gridfall_input.js - the web transport (WS-2)

   One module, injected by scripts/pack_viewer.py into the GridEd Studio, that
   does in the browser what src/input/transport*.hpp does natively:

     * Gamepad API  -> standard-layout RawInput -> the C++ router's gamepad
       semantics (radial dead zone, quadratic response, trigger hysteresis,
       rising-edge latches), producing a CommandFrame-shaped intent.
     * Pointer Events -> the generated touch layout from src/input/touch.hpp:
       a floating movement stick, a drag-look zone and the 8-cell action
       ladder, with per-pointer ownership so a cancel never sticks a control.
     * WebHID -> the DualSense output report, byte-identical to
       src/input/dualsense_edge_hid.hpp (48 B USB report 0x02 / 78 B Bluetooth
       report 0x31 with CRC32 over 0xA2 + the report), carrying the adaptive
       trigger effects, the Venom/ATU/radio lightbar and the mute-LED pulse.
       WebHID input reports are decoded too, which is how the browser gets the
       DualSense gyro (the Gamepad API does not expose it).

   tools/ci/check_transport.js (gate 21) replays content/golden/hid_reports.json,
   which the C++ runtime writes with --hidtest, through this file and requires
   every byte to match.
   =========================================================================== */
(function (root) {
  "use strict";

  // ---- W3C standard gamepad layout (same indices as transport::w3c) --------
  const W3C = { South: 0, East: 1, West: 2, North: 3, L1: 4, R1: 5, L2: 6, R2: 7, Back: 8, Start: 9,
                L3: 10, R3: 11, DUp: 12, DDown: 13, DLeft: 14, DRight: 15, Guide: 16, Touchpad: 17,
                Mute: 18, Paddle1: 19, Paddle2: 20, Paddle3: 21, Paddle4: 22 };
  const bit = (i) => (1 << i) >>> 0;

  // ===========================================================================
  // 1. DualSense output report (port of dualsense_edge_hid.hpp)
  // ===========================================================================
  const WEAPON = { None: 0, Suppressed9mm: 1, Carbine800: 2, Breacher12ga: 3, Grenade40mm: 4,
                   StructuralCharge: 5, CqcBlade: 6 };
  const MODE = { Off: 0x05, Feedback: 0x21, Weapon: 0x25, Vibration: 0x26 };
  // {mode, start_zone, end_zone, strength, frequency_hz} - profile_for_weapon()
  const TRIGGER_PROFILE = {
    1: [MODE.Weapon, 4, 6, 5, 0],
    2: [MODE.Vibration, 3, 0, 7, 13],
    3: [MODE.Weapon, 2, 6, 8, 0],
    4: [MODE.Feedback, 2, 0, 8, 0],
    5: [MODE.Feedback, 1, 0, 6, 0],
  };
  // the studio's own weapon ids -> engine WeaponId (for trigger feel)
  const STUDIO_WEAPON = { "9mm-suppressed": 1, "45-sidearm": 1, "smg-9": 2, "carbine-800": 2,
                          "12ga-breacher": 3, "40mm-gl": 4, "charge": 5, "blade": 6 };

  const OFF = { ReportId: 0, ValidFlags0: 1, ValidFlags1: 2, MotorRight: 3, MotorLeft: 4, MuteLed: 9,
                TriggerRight: 11, TriggerLeft: 22, ValidFlags2: 39, LightbarSetup: 42, Brightness: 43,
                PlayerLeds: 44, LedR: 45, LedG: 46, LedB: 47 };
  const USB_SIZE = 48, BT_SIZE = 78;

  const clampu = (v, lo, hi) => (v < lo ? lo : (v > hi ? hi : v));

  function encodeTriggerBlock(out, at, weaponId) {
    for (let i = 0; i < 11; i++) out[at + i] = 0;
    const p = TRIGGER_PROFILE[weaponId];
    if (!p) { out[at] = MODE.Off; return; }
    const [mode, startZ, endZ, strength, freq] = p;
    out[at] = mode;
    if (mode === MODE.Feedback || mode === MODE.Vibration) {
      // zones start..9 are active; each active zone carries the same 3-bit level.
      // Closed form: the zone mask is the top (10 - start) of 10 bits, and the
      // level word is the level times 0x09249249 (a 1 every third bit), cut to
      // the active zones' fields
      const start = clampu(startZ, 0, 9), level = clampu(strength, 1, 8) - 1;
      const zones = 0x3ff & ~((1 << start) - 1);
      const levels = ((level * 0x09249249) & (0x3fffffff & ~((1 << (3 * start)) - 1))) >>> 0;
      out[at + 1] = zones & 0xff; out[at + 2] = (zones >>> 8) & 0xff;
      for (let i = 0; i < 4; i++) out[at + 3 + i] = (levels >>> (8 * i)) & 0xff;
      if (mode === MODE.Vibration) out[at + 9] = clampu(freq, 1, 255);
    } else if (mode === MODE.Weapon) {
      const start = clampu(startZ, 2, 7), end = clampu(endZ, start + 1, 8);
      const z = (1 << start) | (1 << end);
      out[at + 1] = z & 0xff; out[at + 2] = (z >>> 8) & 0xff;
      out[at + 3] = clampu(strength, 1, 8) - 1;
    }
  }

  const LIGHTBAR = {
    noir:  [12, 38, 96],
    venom: [0, 255, 64],
    atu:   [255, 10, 10],
    radio: [255, 150, 0],
  };
  const PULSE = { venom: 48, atu: 20, radio: 30 };
  const PLAYER_LEDS = [0x04, 0x0a, 0x15, 0x1b];

  // Integer triangle wave 96..255, identical to pulse_level() in C++.
  function pulseLevel(tick, period) {
    const half = (period / 2) | 0;
    const phase = tick % period;
    const dist = phase < half ? phase : period - phase;
    return 255 - (((159 * dist) / half) | 0);
  }
  const scaleChannel = (c, level) => ((c * level + 127) / 255) | 0;

  // state: {venom, radio, tier, tick, player}
  function lightbarFor(st) {
    let key = "noir";
    if (st.venom) key = "venom";
    else if ((st.tier | 0) >= 6) key = "atu";
    else if (st.radio) key = "radio";
    const c = LIGHTBAR[key];
    if (key === "noir") return { key, r: c[0], g: c[1], b: c[2] };
    const lv = pulseLevel((st.tick >>> 0), PULSE[key]);
    return { key, r: scaleChannel(c[0], lv), g: scaleChannel(c[1], lv), b: scaleChannel(c[2], lv) };
  }

  function buildUsbReport(st, leftWeapon, rightWeapon, bass, snap) {
    const out = new Uint8Array(USB_SIZE);
    out[OFF.ReportId] = 0x02;
    out[OFF.ValidFlags0] = 0x0f;
    out[OFF.ValidFlags1] = 0x15;
    out[OFF.MotorRight] = snap & 0xff;
    out[OFF.MotorLeft] = bass & 0xff;
    out[OFF.MuteLed] = st.radio ? 0x02 : 0x00;
    encodeTriggerBlock(out, OFF.TriggerRight, rightWeapon);
    encodeTriggerBlock(out, OFF.TriggerLeft, leftWeapon);
    out[OFF.ValidFlags2] = 0x00;
    const lb = lightbarFor(st);
    out[OFF.LightbarSetup] = 0x00;
    out[OFF.Brightness] = 0x02;
    out[OFF.PlayerLeds] = PLAYER_LEDS[(st.player | 0) & 3];
    out[OFF.LedR] = lb.r; out[OFF.LedG] = lb.g; out[OFF.LedB] = lb.b;
    return out;
  }

  const CRC_TABLE = (() => {
    const t = new Uint32Array(256);
    for (let n = 0; n < 256; n++) {
      let c = n;
      for (let k = 0; k < 8; k++) c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
      t[n] = c >>> 0;
    }
    return t;
  })();
  function crc32(bytes, start, len, seedByte) {
    let c = 0xffffffff;
    if (seedByte !== undefined) c = CRC_TABLE[(c ^ seedByte) & 0xff] ^ (c >>> 8);
    for (let i = 0; i < len; i++) c = CRC_TABLE[(c ^ bytes[start + i]) & 0xff] ^ (c >>> 8);
    return (c ^ 0xffffffff) >>> 0;
  }

  function buildBtReport(usb, seq) {
    const out = new Uint8Array(BT_SIZE);
    out[0] = 0x31;
    out[1] = ((seq & 0x0f) << 4) & 0xff;
    out[2] = 0x10;
    out.set(usb.subarray(1, USB_SIZE), 3);
    const crc = crc32(out, 0, 74, 0xa2);
    out[74] = crc & 0xff; out[75] = (crc >>> 8) & 0xff; out[76] = (crc >>> 16) & 0xff; out[77] = (crc >>> 24) & 0xff;
    return out;
  }

  // ===========================================================================
  // 2. DualSense input report decoder (WebHID inputreport: id + data without id)
  // ===========================================================================
  // float32 arithmetic exactly as transport.hpp does it (c * (1.0f / 127.0f)):
  // the products are exact in double, so one fround reproduces the C++ bits
  const INV127 = Math.fround(1 / 127), INV128 = Math.fround(1 / 128), INV255 = Math.fround(1 / 255);
  const stickU8 = (v) => { const c = v - 128; return Math.fround(c * (v < 128 ? INV128 : INV127)); };
  const unitU8 = (v) => Math.fround(v * INV255);
  const HAT = [0x1, 0x9, 0x8, 0xa, 0x2, 0x6, 0x4, 0x5];
  function hatButtons(h) {
    if (h > 7) return 0;
    const d = HAT[h];
    let b = 0;
    if (d & 1) b |= bit(W3C.DUp);
    if (d & 2) b |= bit(W3C.DDown);
    if (d & 4) b |= bit(W3C.DLeft);
    if (d & 8) b |= bit(W3C.DRight);
    return b;
  }
  function decodeButtons(b0, b1, b2, edge) {
    let b = hatButtons(b0 & 0x0f);
    if (b0 & 0x10) b |= bit(W3C.West);
    if (b0 & 0x20) b |= bit(W3C.South);
    if (b0 & 0x40) b |= bit(W3C.East);
    if (b0 & 0x80) b |= bit(W3C.North);
    if (b1 & 0x01) b |= bit(W3C.L1);
    if (b1 & 0x02) b |= bit(W3C.R1);
    if (b1 & 0x04) b |= bit(W3C.L2);
    if (b1 & 0x08) b |= bit(W3C.R2);
    if (b1 & 0x10) b |= bit(W3C.Back);
    if (b1 & 0x20) b |= bit(W3C.Start);
    if (b1 & 0x40) b |= bit(W3C.L3);
    if (b1 & 0x80) b |= bit(W3C.R3);
    if (b2 & 0x01) b |= bit(W3C.Guide);
    if (b2 & 0x02) b |= bit(W3C.Touchpad);
    if (b2 & 0x04) b |= bit(W3C.Mute);
    if (edge) {
      if (b2 & 0x80) b |= bit(W3C.Paddle1);
      if (b2 & 0x40) b |= bit(W3C.Paddle2);
      if (b2 & 0x20) b |= bit(W3C.Paddle3);
      if (b2 & 0x10) b |= bit(W3C.Paddle4);
    }
    return b >>> 0;
  }
  const GYRO_SCALE = Math.fround(Math.fround(0.017453292519943295) / 16);   // raw gyro: 16 counts per deg/s
  const s16 = (lo, hi) => { const u = lo | (hi << 8); return u & 0x8000 ? u - 0x10000 : u; };

  // full report bytes including the id byte at [0]; returns null when invalid
  function decodeDualSense(bytes, edge) {
    if (!bytes || bytes.length < 1) return null;
    let s;
    if (bytes[0] === 0x01 && bytes.length >= 64) s = 1;
    else if (bytes[0] === 0x31 && bytes.length >= 78) {
      const want = crc32(bytes, 0, 74, 0xa1);
      const got = (bytes[74] | (bytes[75] << 8) | (bytes[76] << 16) | (bytes[77] << 24)) >>> 0;
      if (want !== got) return null;
      s = 2;
    } else if (bytes[0] === 0x01 && bytes.length >= 10) {
      return { buttons: decodeButtons(bytes[5], bytes[6], bytes[7] & 0x03, false),
               axes: [stickU8(bytes[1]), stickU8(bytes[2]), stickU8(bytes[3]), stickU8(bytes[4]),
                      unitU8(bytes[8]), unitU8(bytes[9])], gyro: [0, 0, 0] };
    } else return null;
    const g = [0, 1, 2].map((i) => Math.fround(s16(bytes[s + 15 + 2 * i], bytes[s + 16 + 2 * i]) * GYRO_SCALE));
    return {
      buttons: decodeButtons(bytes[s + 7], bytes[s + 8], bytes[s + 9], edge),
      axes: [stickU8(bytes[s]), stickU8(bytes[s + 1]), stickU8(bytes[s + 2]), stickU8(bytes[s + 3]),
             unitU8(bytes[s + 4]), unitU8(bytes[s + 5])],
      gyro: g,
    };
  }

  // ===========================================================================
  // 3. Gamepad API -> intent (the C++ router's gamepad semantics)
  // ===========================================================================
  const PAD_CFG = { deadIn: 0.16, lookSpeed: 3.1, firePress: 0.35, fireRelease: 0.25,
                    gyroDead: 0.03, gyroGain: 1.0 };

  function rawFromGamepad(gp) {
    const raw = { buttons: 0, axes: [0, 0, 0, 0, 0, 0], gyro: [0, 0, 0] };
    if (!gp) return raw;
    const ax = gp.axes || [], bt = gp.buttons || [];
    for (let i = 0; i < 4 && i < ax.length; i++) raw.axes[i] = Number.isFinite(ax[i]) ? ax[i] : 0;
    raw.axes[4] = bt[6] ? (Number.isFinite(bt[6].value) ? bt[6].value : (bt[6].pressed ? 1 : 0)) : 0;
    raw.axes[5] = bt[7] ? (Number.isFinite(bt[7].value) ? bt[7].value : (bt[7].pressed ? 1 : 0)) : 0;
    for (let i = 0; i < bt.length && i < 24; i++)
      if (bt[i] && (bt[i].pressed || bt[i].value > 0.5)) raw.buttons = (raw.buttons | bit(i)) >>> 0;
    return raw;
  }

  function stickAxis(x, y, deadIn) {
    x = clampu(x, -1, 1); y = clampu(y, -1, 1);
    const m = Math.sqrt(x * x + y * y);
    if (m < deadIn) return [0, 0];
    let t = clampu((m - deadIn) / (1 - deadIn), 0, 1);
    t = t * t;
    return [(x / m) * t, (y / m) * t];
  }

  function createPadRouter(cfg) {
    return { cfg: Object.assign({}, PAD_CFG, cfg || {}), prev: 0, fireR: 0, fireL: 0 };
  }

  // Returns {move_x, move_z, look_yaw, look_pitch, fire, fire_left, swap, crouch,
  // sprint, venom, mount, interact, jump, reload} for one poll of `raw`.
  function routePad(R, raw, dt) {
    dt = clampu(dt || 0, 0, 0.1);
    const c = R.cfg, cur = raw.buttons >>> 0, prev = R.prev >>> 0;
    const held = (i) => ((cur | prev) & bit(i)) !== 0;
    const now = (i) => (cur & bit(i)) !== 0;
    const edge = (i) => (cur & bit(i)) !== 0 && (prev & bit(i)) === 0;
    const r2 = clampu(raw.axes[5] || 0, 0, 1), l2 = clampu(raw.axes[4] || 0, 0, 1);
    R.fireR = R.fireR ? (r2 > c.fireRelease ? 1 : 0) : (r2 > c.firePress ? 1 : 0);
    R.fireL = R.fireL ? (l2 > c.fireRelease ? 1 : 0) : (l2 > c.firePress ? 1 : 0);
    const [mx, my] = stickAxis(raw.axes[0] || 0, raw.axes[1] || 0, c.deadIn);
    const [lx, ly] = stickAxis(raw.axes[2] || 0, raw.axes[3] || 0, c.deadIn);
    // look_yaw is a WORLD yaw delta, the same quantity the C++ router adds to
    // aim_yaw: yaw is a right-hand turn about +Y, so stick right = negative.
    let yaw = -lx * c.lookSpeed * dt, pitch = -ly * c.lookSpeed * dt;
    if (raw.gyro) {
      let gy = raw.gyro[1] || 0, gx = raw.gyro[0] || 0;
      if (Math.abs(gy) < c.gyroDead) gy = 0;
      if (Math.abs(gx) < c.gyroDead) gx = 0;
      // pad frame: X right, Y up, Z toward the player, right-handed rates
      yaw += gy * c.gyroGain * dt;          // +gy turns the pad left = larger world yaw
      pitch += gx * c.gyroGain * dt;        // +gx tips the nose up = look up
    }
    const f = {
      move_x: mx, move_z: -my, look_yaw: yaw, look_pitch: pitch,
      fire: R.fireR, fire_left: R.fireL,
      swap: edge(W3C.North) ? 1 : 0,
      crouch: held(W3C.West) ? 1 : 0,
      sprint: held(W3C.L3) ? 1 : 0,
      venom: (held(W3C.R3) || held(W3C.L1)) ? 1 : 0,
      mount: edge(W3C.Back) ? 1 : 0,
      interact: edge(W3C.Start) ? 1 : 0,
      jump: now(W3C.South) ? 1 : 0,          // studio-only: the browser sandbox has a jump
      reload: edge(W3C.East) ? 1 : 0,        // studio-only: manual reload / redeploy
    };
    R.prev = cur;
    return f;
  }

  // ===========================================================================
  // 4. Touch: generated layout (port of touch.hpp), floating stick, 8-cell ladder
  // ===========================================================================
  const TB = ["Fire", "FireLeft", "Swap", "Crouch", "Sprint", "Venom", "Mount", "Interact"];
  const TB_LABEL = { Fire: "FIRE", FireLeft: "FIRE L", Swap: "SWAP", Crouch: "CROUCH", Sprint: "SPRINT",
                     Venom: "VENOM", Mount: "MOUNT", Interact: "USE" };
  const rect = (x, y, w, h) => ({ x, y, w, h });
  const contains = (r, px, py) => px >= r.x && px <= r.x + r.w && py >= r.y && py <= r.y + r.h;
  const overlaps = (a, b) => !(a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y);

  function makeTouchLayout(w, h, insets, leftHanded, minTarget, scale) {
    minTarget = minTarget > 0 ? minTarget : 44; scale = scale || 1;
    insets = insets || { left: 0, top: 0, right: 0, bottom: 0 };
    const L = { screen_w: w, screen_h: h, insets, left_handed: !!leftHanded, min_target_px: minTarget,
                button: [], stick_radius_px: 0 };
    const edge = 24 * scale;
    const x0 = insets.left + edge, y0 = insets.top + edge;
    const x1 = w - insets.right - edge, y1 = h - insets.bottom - edge;
    const W = Math.max(1, x1 - x0), H = Math.max(1, y1 - y0);
    const zoneW = W * 0.38, zoneH = H * 0.62;
    if (!leftHanded) {
      L.stick_zone = rect(x0, y1 - zoneH, zoneW, zoneH);
      L.look_zone = rect(x0 + zoneW, y0, W - zoneW, H);
    } else {
      L.stick_zone = rect(x1 - zoneW, y1 - zoneH, zoneW, zoneH);
      L.look_zone = rect(x0, y0, W - zoneW, H);
    }
    L.stick_radius_px = zoneW * 0.34;
    const m = L.min_target_px;
    let k = 1.55, gap = 12 * scale;
    const mid = m * 1.15, sml = m, availW = W - zoneW;
    let big = m * k;
    if (big + mid + sml + 2 * gap > availW) { k = 1.35; gap = 10 * scale; big = m * k; }
    if (big + mid + sml + 2 * gap > availW) { k = 1.15; gap = 8 * scale; big = m * k; }
    if (big + mid + sml + 2 * gap > availW) { k = 1.00; gap = 6 * scale; big = m * k; }
    const need = big + mid + sml + 2 * gap;
    const bx0 = leftHanded ? x0 : (x1 - need);
    const col = [big + gap + mid + gap, big + gap, 0];
    const cw = [sml, mid, big], ch = [sml, mid, big], row = col;
    const place = (name, c, r) => {
      const ox = leftHanded ? col[c] : (need - col[c] - cw[c]);
      const oy = y1 - row[r] - ch[r];
      L.button[TB.indexOf(name)] = rect(bx0 + ox, oy, cw[c], ch[r]);
    };
    place("Fire", 2, 2); place("FireLeft", 1, 2); place("Swap", 2, 1); place("Crouch", 1, 1);
    place("Sprint", 0, 2); place("Venom", 0, 1); place("Mount", 1, 0); place("Interact", 0, 0);
    for (const b of L.button) {
      if (b.x < x0) b.x = x0;
      if (b.y < y0) b.y = y0;
      if (b.x + b.w > x1) b.x = x1 - b.w;
      if (b.y + b.h > y1) b.y = y1 - b.h;
    }
    return L;
  }

  function layoutValid(L) {
    const edge = 24;
    const x0 = L.insets.left + edge, y0 = L.insets.top + edge;
    const x1 = L.screen_w - L.insets.right - edge, y1 = L.screen_h - L.insets.bottom - edge;
    for (let i = 0; i < L.button.length; i++) {
      const b = L.button[i];
      if (b.w < L.min_target_px - 0.5 || b.h < L.min_target_px - 0.5) return "target below HIG minimum";
      if (b.x < x0 - 0.5 || b.y < y0 - 0.5 || b.x + b.w > x1 + 0.5 || b.y + b.h > y1 + 0.5) return "button outside the safe area";
      for (let j = i + 1; j < L.button.length; j++) if (overlaps(b, L.button[j])) return "buttons overlap";
      if (overlaps(b, L.stick_zone)) return "button inside the movement zone";
    }
    if (L.stick_zone.w <= 0 || L.stick_zone.h <= 0) return "empty movement zone";
    if (overlaps(L.stick_zone, L.look_zone)) return "movement and look zones overlap";
    return "ok";
  }

  // Touch controller: owns pointer ids; feed it Pointer Events, read intent.
  function createTouch(w, h, insets, leftHanded) {
    return {
      layout: makeTouchLayout(w, h, insets, leftHanded),
      stick: { active: 0, engaged: 0, x: 0, y: 0, ox: 0, oy: 0, id: -1 },
      look: { active: 0, id: -1, lx: 0, ly: 0, ax: 0, ay: 0 },
      cells: new Array(8).fill(-1),       // pointer id holding each cell, -1 = free
      prevCells: new Array(8).fill(0),
      cfg: { deadIn: 0.18, deadOut: 0.11, sens: 0.0028 },
    };
  }
  function touchResize(T, w, h, insets, leftHanded) {
    if (T.layout.screen_w === w && T.layout.screen_h === h) return;
    T.layout = makeTouchLayout(w, h, insets || T.layout.insets, leftHanded === undefined ? T.layout.left_handed : leftHanded);
    touchCancelAll(T);
  }
  function touchDown(T, id, x, y) {
    const L = T.layout;
    for (let b = 0; b < 8; b++) {
      if (contains(L.button[b], x, y)) { T.cells[b] = id; return "cell:" + TB[b]; }
    }
    if (!T.stick.active && contains(L.stick_zone, x, y)) {
      Object.assign(T.stick, { active: 1, engaged: 0, x: 0, y: 0, ox: x, oy: y, id });
      return "stick";
    }
    if (!T.look.active && contains(L.look_zone, x, y)) {
      Object.assign(T.look, { active: 1, id, lx: x, ly: y, ax: 0, ay: 0 });
      return "look";
    }
    return "none";
  }
  function touchMove(T, id, x, y) {
    const s = T.stick, c = T.cfg;
    if (s.active && s.id === id) {
      const dx = x - s.ox, dy = y - s.oy, m = Math.sqrt(dx * dx + dy * dy);
      const r = Math.max(1, T.layout.stick_radius_px), norm = m / r;
      if (!s.engaged && norm > c.deadIn) s.engaged = 1;
      if (s.engaged && norm < c.deadOut) s.engaged = 0;
      if (!s.engaged || m < 1e-4) { s.x = 0; s.y = 0; }
      else {
        const zero = c.deadOut;
        let t = clampu((norm - zero) / (1 - zero), 0, 1);
        t = t * t;
        s.x = (dx / m) * t; s.y = (dy / m) * t;
      }
    }
    const l = T.look;
    if (l.active && l.id === id) { l.ax += x - l.lx; l.ay += y - l.ly; l.lx = x; l.ly = y; }
  }
  function touchUp(T, id) {
    if (T.stick.active && T.stick.id === id) Object.assign(T.stick, { active: 0, engaged: 0, x: 0, y: 0, id: -1 });
    if (T.look.active && T.look.id === id) Object.assign(T.look, { active: 0, id: -1, ax: 0, ay: 0 });
    for (let b = 0; b < 8; b++) if (T.cells[b] === id) T.cells[b] = -1;
  }
  function touchCancelAll(T) {
    Object.assign(T.stick, { active: 0, engaged: 0, x: 0, y: 0, id: -1 });
    Object.assign(T.look, { active: 0, id: -1, ax: 0, ay: 0 });
    T.cells.fill(-1);
  }
  // Consumes accumulated look motion; edges for Swap/Mount/Interact.
  function touchIntent(T) {
    const on = (name) => T.cells[TB.indexOf(name)] !== -1 ? 1 : 0;
    const edge = (name) => { const i = TB.indexOf(name); return (T.cells[i] !== -1 && !T.prevCells[i]) ? 1 : 0; };
    const f = {
      move_x: T.stick.x, move_z: -T.stick.y,
      look_yaw: -T.look.ax * T.cfg.sens, look_pitch: -T.look.ay * T.cfg.sens,   // drag right = turn right = -yaw
      fire: on("Fire"), fire_left: on("FireLeft"), crouch: on("Crouch"), sprint: on("Sprint"),
      venom: on("Venom"), swap: edge("Swap"), mount: edge("Mount"), interact: edge("Interact"),
      jump: 0, reload: 0,
    };
    T.look.ax = 0; T.look.ay = 0;
    for (let i = 0; i < 8; i++) T.prevCells[i] = T.cells[i] !== -1 ? 1 : 0;
    return f;
  }

  // ===========================================================================
  // 5. WebHID session: open a DualSense, keep the output report flowing
  // ===========================================================================
  const HID_FILTERS = [{ vendorId: 0x054c, productId: 0x0ce6 }, { vendorId: 0x054c, productId: 0x0df2 }];

  function isBluetoothDevice(dev) {
    // over Bluetooth the descriptor declares output report 0x31; over USB, 0x02
    const cols = (dev && dev.collections) || [];
    for (const c of cols) for (const r of (c.outputReports || [])) if (r.reportId === 0x31) return true;
    return false;
  }

  function createHidSession(dev) {
    return { dev, bt: isBluetoothDevice(dev), edge: dev ? dev.productId === 0x0df2 : false, seq: 0,
             last: null, lastKey: "", sent: 0, errors: 0, input: null, inputs: 0, badInputs: 0, sinceSend: 0 };
  }

  // Builds the frame's report and sends it when it changed (or every 30 frames
  // as a keep-alive). Returns the bytes sent (full report incl. id) or null.
  function hidSendFrame(S, st, leftWeapon, rightWeapon, bass, snap) {
    if (!S || !S.dev) return null;
    const usb = buildUsbReport(st, leftWeapon, rightWeapon, bass, snap);
    const key = Array.prototype.join.call(usb, ",");
    S.sinceSend++;
    if (key === S.lastKey && S.sinceSend < 30) return null;
    let full;
    if (S.bt) { full = buildBtReport(usb, S.seq); S.seq = (S.seq + 1) & 0x0f; }
    else full = usb;
    S.lastKey = key; S.last = full; S.sinceSend = 0;
    try {
      const p = S.dev.sendReport(full[0], full.subarray(1));
      S.sent++;
      if (p && typeof p.catch === "function") p.catch(() => { S.errors++; });
    } catch (e) { S.errors++; }
    return full;
  }

  function hidOnInput(S, reportId, dataView) {
    const n = dataView.byteLength;
    const bytes = new Uint8Array(n + 1);
    bytes[0] = reportId;
    for (let i = 0; i < n; i++) bytes[i + 1] = dataView.getUint8(i);
    const r = decodeDualSense(bytes, S.edge);
    if (r) { S.input = r; S.inputs++; } else S.badInputs++;
    return r;
  }

  async function hidConnect(nav) {
    nav = nav || (typeof navigator !== "undefined" ? navigator : null);
    if (!nav || !nav.hid || !nav.hid.requestDevice) return { ok: false, why: "WebHID not available in this browser" };
    const list = await nav.hid.requestDevice({ filters: HID_FILTERS });
    const dev = list && list[0];
    if (!dev) return { ok: false, why: "no controller chosen" };
    if (!dev.opened) await dev.open();
    const S = createHidSession(dev);
    // Bluetooth pads send the full 0x31 report only after the calibration
    // feature report has been read
    if (S.bt && dev.receiveFeatureReport) { try { await dev.receiveFeatureReport(0x05); } catch (e) { /* older firmware */ } }
    dev.addEventListener("inputreport", (e) => hidOnInput(S, e.reportId, e.data));
    return { ok: true, session: S };
  }

  root.GFInput = {
    W3C, WEAPON, MODE, STUDIO_WEAPON, TB, TB_LABEL, USB_SIZE, BT_SIZE,
    encodeTriggerBlock, lightbarFor, pulseLevel, buildUsbReport, buildBtReport, crc32, decodeDualSense,
    rawFromGamepad, createPadRouter, routePad, stickAxis,
    makeTouchLayout, layoutValid, createTouch, touchResize, touchDown, touchMove, touchUp, touchCancelAll, touchIntent,
    HID_FILTERS, isBluetoothDevice, createHidSession, hidSendFrame, hidOnInput, hidConnect,
  };
})(typeof window !== "undefined" ? window : globalThis);
