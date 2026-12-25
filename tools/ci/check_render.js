#!/usr/bin/env node
// Real-browser render gate: renders the packed viewer in Chromium and asserts on
// the actual pixels.
//
// Why this exists
// ---------------
// tools/ci/check_studio.js drives the studio against a *stub* WebGL2 context. That
// proves GL state law - VAO attribute scoping, divisors, buffer bindings, FBO
// completeness - but it cannot see a pixel. A draw whose instance attributes are
// all zero still "succeeds": it draws a zero-area point, the screenshot is empty,
// and every stub-level assertion passes. That is exactly how the Windows
// "everything invisible" bug survived a green gate.
//
// This script closes that hole. It reads the framebuffer with gl.readPixels()
// (GL only - never the composited page, so DOM panels and the 2D HUD cannot be
// mistaken for 3D geometry) and measures:
//
//   1. the frame is not black;
//   2. the instanced world is real view-dependent geometry (it changes when the
//      camera moves);
//   3. the dual-wield viewmodel survives with the world hidden;
//   4. firing produces a flash per hand, flash-sized, unoccluded;
//   5. the flash is white-hot although its albedo is the weapon colour, which is
//      only possible if the emissive term survived the unlit branch;
//   6. tracers are drawn on fire and decay when idle;
//   7. the 2D HUD canvas carries text (read from the hud canvas itself).
//
// Honesty: this runs Chromium on ANGLE over Vulkan/SwiftShader, a CPU
// rasteriser. A pass does not prove the Windows D3D11/ANGLE path renders - that
// still needs a real Windows box - but it does prove the geometry is well formed
// for an independent implementation of the GL pipeline, and that the viewmodel,
// flashes and tracers place correctly in screen space.
//
// Usage: node tools/ci/check_render.js [viewer.html] [--out dir] [--evidence]
// Exit: 0 pass, 1 fail, 2 skip (playwright/chromium absent).

const fs = require("fs");
const path = require("path");

const argv = process.argv.slice(2);
const file = argv[0] && !argv[0].startsWith("--") ? argv[0] : "viewer/grided_studio.html";
const OUT = argv.includes("--out") ? argv[argv.indexOf("--out") + 1] : "docs/evidence";

const fails = [];
function ok(m) { console.log("  ok   " + m); }
function fail(m) { fails.push(m); console.log("  FAIL " + m); }

// Minimal PNG reader for Playwright's own screenshots (8-bit RGB/RGBA, not
// interlaced), so the disclaimer and console checks count real composited
// pixels rather than trusting the DOM.
function decodePng(buf) {
  const zlib = require("zlib");
  let w = 0, h = 0, ch = 0;
  const idat = [];
  for (let o = 8; o < buf.length;) {
    const len = buf.readUInt32BE(o), type = buf.toString("ascii", o + 4, o + 8);
    const d = buf.subarray(o + 8, o + 8 + len);
    if (type === "IHDR") {
      w = d.readUInt32BE(0); h = d.readUInt32BE(4);
      if (d[8] !== 8 || d[12] !== 0) throw new Error("unsupported PNG");
      ch = d[9] === 6 ? 4 : d[9] === 2 ? 3 : 0;
      if (!ch) throw new Error("unsupported PNG colour type " + d[9]);
    } else if (type === "IDAT") idat.push(d);
    else if (type === "IEND") break;
    o += 12 + len;
  }
  const raw = zlib.inflateSync(Buffer.concat(idat)), stride = w * ch;
  const out = Buffer.alloc(w * h * 4), prev = Buffer.alloc(stride), cur = Buffer.alloc(stride);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (stride + 1)], row = raw.subarray(y * (stride + 1) + 1, (y + 1) * (stride + 1));
    for (let x = 0; x < stride; x++) {
      const a = x >= ch ? cur[x - ch] : 0, b = prev[x], c = x >= ch ? prev[x - ch] : 0;
      let v = row[x];
      if (f === 1) v += a; else if (f === 2) v += b; else if (f === 3) v += (a + b) >> 1;
      else if (f === 4) { const p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c);
        v += pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }
      cur[x] = v & 255;
    }
    for (let x = 0; x < w; x++) {
      const i = (y * w + x) * 4;
      out[i] = cur[x * ch]; out[i + 1] = cur[x * ch + 1]; out[i + 2] = cur[x * ch + 2]; out[i + 3] = ch === 4 ? cur[x * ch + 3] : 255;
    }
    cur.copy(prev);
  }
  return { w, h, px: out };
}
function countPx(img, rect, pred) {
  const [x0, x1, y0, y1] = rect || [0, img.w, 0, img.h];
  let n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
    const i = (y * img.w + x) * 4;
    if (pred(img.px[i], img.px[i + 1], img.px[i + 2])) n++;
  }
  return n;
}
const isCrimson = (r, g, b) => r > 150 && g < 60 && b < 90;
const isDark = (r, g, b) => r + g + b < 40;

// Region rects are in canvas pixels, top-left origin (readPixels is bottom-up,
// the page helper flips it). They are deliberately inset from the DOM panels.
const R = {
  play: [240, 920, 120, 640],
  leftGun: [380, 600, 360, 640],
  rightGun: [660, 900, 360, 640],
};

(async () => {
  let chromium;
  try { ({ chromium } = require("playwright")); }
  catch (e) { console.log("SKIP render: playwright is not installed (pixels NOT verified)"); process.exit(2); }

  const target = path.resolve(file);
  if (!fs.existsSync(target)) { console.log("FAIL render: missing " + target); process.exit(1); }
  fs.mkdirSync(OUT, { recursive: true });

  const browser = await chromium.launch({
    args: ["--no-sandbox", "--disable-gpu-sandbox", "--use-gl=angle",
      "--use-angle=swiftshader", "--enable-unsafe-swiftshader",
      "--allow-file-access-from-files"],
  });
  const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
  // a software-rasterised frame can take seconds and the post-click screenshot
  // waits out the pointer-lock banner, so 30 s timed out on a busy machine
  page.setDefaultTimeout(120000);
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.message));

  await page.goto("file://" + target, { waitUntil: "load" });
  await page.waitForFunction("window.__studioReady === true", { timeout: 30000 });
  await page.waitForTimeout(900);

  // --- WS-7: the RATED M content disclaimer is the first thing on screen ---
  const gateDom = await page.evaluate(() => {
    const g = document.getElementById("bootGate"), cs = getComputedStyle(g), r = g.getBoundingClientRect();
    const pts = [[640, 360], [20, 20], [1260, 20], [20, 700], [1260, 700]];
    const onTop = pts.filter(([x, y]) => g.contains(document.elementFromPoint(x, y))).length;
    return { display: cs.display, w: r.width, h: r.height, onTop, text: g.innerText,
      shown: window.__studio.bootGate.state.shown, ticks: window.__studio.live.ticks };
  });
  await page.waitForTimeout(500);
  const ticksBehind = (await page.evaluate(() => window.__studio.live.ticks)) - gateDom.ticks;
  const gateShot = await page.screenshot({ path: path.join(OUT, "frame_disclaimer.png") });
  const gateImg = decodePng(gateShot);
  const gatePx = { crimson: countPx(gateImg, null, isCrimson), dark: countPx(gateImg, null, isDark), total: gateImg.w * gateImg.h };
  await page.locator("#bootGo").click();
  await page.waitForTimeout(250);
  const gateAfter = await page.evaluate(() => {
    const g = document.getElementById("bootGate"), st = window.__studio;
    const top = document.elementFromPoint(640, 360);
    return { display: getComputedStyle(g).display, via: st.bootGate.state.via, shown: st.bootGate.state.shown,
      top: top ? top.id || top.tagName : "", live: st.live.on, camHit: st.camHit.state.enabled };
  });
  const cutShot = decodePng(await page.screenshot());
  const cutCrimson = countPx(cutShot, null, isCrimson);

  const info = await page.evaluate(() => {
    const g = document.createElement("canvas").getContext("webgl2");
    if (!g) return { webgl2: false };
    const d = g.getExtension("WEBGL_debug_renderer_info");
    return { webgl2: true, version: g.getParameter(g.VERSION),
      renderer: d ? g.getParameter(d.UNMASKED_RENDERER_WEBGL) : "?" };
  });
  if (!info.webgl2) { console.log("FAIL render: no WebGL2 context"); await browser.close(); process.exit(1); }
  console.log("renderer      " + info.renderer);
  // WS-8: on a software rasteriser the legacy forward renderer is the default,
  // so every check above this block measures the fallback path.
  const photoBoot = await page.evaluate(() => {
    const p = window.__studio.photo.state();
    return { active: p.active, ok: p.ok, software: p.software, reason: p.reason, models: p.models };
  });

  const stats = await page.evaluate(() => {
    const st = window.__studio, g = st.glDiagnostics(), d = st.drawStats();
    return { drawCalls: d.drawCalls, instances: d.instances, triangles: d.triangles,
      err: g.err, fboStatus: g.fboStatus, stride: g.stride,
      attrs: g.instanced.length,
      divisors: g.instanced.map((a) => a.divisor),
      hp: st.live.player.hp, overcharge: st.live.player.overcharge };
  });
  console.log("draw stats    " + stats.drawCalls + " draws, " + stats.instances
    + " instances, " + stats.triangles + " triangles");

  // --- in-page measurement -------------------------------------------------
  // All four states are drawn and read inside ONE evaluate so the buffers can be
  // differenced in the page. Differencing is essential here: the in-world RTT
  // screen is tone-map clipped to near-white and is present in both frames, so
  // any "count the bright pixels" test that is not referenced against the idle
  // frame reports the screen as a muzzle flash. That false positive was measured
  // and is why this code looks the way it does.
  const M = await page.evaluate(({ R, states }) => {
    const st = window.__studio;
    const cv = document.getElementById("gl");
    const gl = cv.getContext("webgl2");
    const w = cv.width, h = cv.height;
    const lum = (c) => (0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]) / 255;
    const rect = (r) => ({ x0: r[0], x1: Math.min(r[1], w), y0: r[2], y1: Math.min(r[3], h) });
    const frames = {};
    for (const [name, setup] of states) {
      new Function("st", setup)(st);
      st.draw();
      const buf = new Uint8Array(w * h * 4);
      gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, buf);
      frames[name] = buf;
    }
    const at = (buf, x, yTop) => {
      const i = ((h - 1 - yTop) * w + x) * 4;
      return [buf[i], buf[i + 1], buf[i + 2]];
    };
    const changed = (a, b, x, y, thr) => {
      const p = at(a, x, y), q = at(b, x, y);
      return Math.abs(p[0] - q[0]) > thr || Math.abs(p[1] - q[1]) > thr || Math.abs(p[2] - q[2]) > thr;
    };
    // count pixels in rect matching fn, optionally only where the reference
    // frame differs (i.e. things this state added)
    const scan = (frame, r, fn, ref, refThr) => {
      const { x0, x1, y0, y1 } = rect(r);
      let n = 0, minx = 1e9, maxx = -1, miny = 1e9, maxy = -1, sx = 0, sy = 0;
      for (let y = y0; y < y1; y++) {
        for (let x = x0; x < x1; x++) {
          if (ref && !changed(frame, ref, x, y, refThr)) continue;
          if (!fn(at(frame, x, y))) continue;
          n++; sx += x; sy += y;
          if (x < minx) minx = x; if (x > maxx) maxx = x;
          if (y < miny) miny = y; if (y > maxy) maxy = y;
        }
      }
      return { n, box: n ? [minx, maxx, miny, maxy] : null,
               cx: n ? sx / n : 0, cy: n ? sy / n : 0 };
    };
    const mean = (frame, r) => {
      const { x0, x1, y0, y1 } = rect(r);
      let s = 0, n = 0;
      for (let y = y0; y < y1; y += 2) for (let x = x0; x < x1; x += 2) { s += lum(at(frame, x, y)); n++; }
      return s / n;
    };
    const lit = (frame, r, t) => {
      const { x0, x1, y0, y1 } = rect(r);
      let n = 0, k = 0;
      for (let y = y0; y < y1; y += 2) for (let x = x0; x < x1; x += 2) { n++; if (lum(at(frame, x, y)) > t) k++; }
      return k / n;
    };

    const boot = frames.boot, fire = frames.fire, sky = frames.sky, moved = frames.moved;
    const skyNoVm = frames.skyNoVm, skyFire = frames.skyFire;
    // A flash is *bright*, not necessarily white: the 12ga's amber muzzle flash
    // never clips blue, so a "near-white" predicate measured it as 12 px and
    // called a perfectly good flash invisible. Brightness plus "this pixel is new
    // relative to the idle frame" is weapon-agnostic.
    // A muzzle flash is self-illuminated: emissive 2.6 plus the unlit path is far
    // above the brightest lambert surface in the alley (the RTT screen, ~0.93).
    // Measured against the muzzle's own projected position it is unambiguous;
    // a global "bright pixel" test is not, because lit concrete is bright too.
    const hot = (c) => lum(c) > 0.72;
    const tracer = (c) => c[2] > 150 && c[2] - c[0] > 25 && c[1] > 120;
    const ink = (c) => lum(c) > 0.12;                              // above the clear colour
    const out = { w, h };
    // The difference between the sky frame with and without the viewmodel IS the
    // weapon: no HUD text, no DOM, no guesswork.
    let vmPx = 0, vmLeft = 0, vmRight = 0;
    {
      const { x0, x1, y0, y1 } = rect(R.play);
      for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) {
        if (!changed(sky, skyNoVm, x, y, 8)) continue;
        vmPx++; if (x < w / 2) vmLeft++; else vmRight++;
      }
    }
    out.vmPx = vmPx; out.vmLeft = vmLeft; out.vmRight = vmRight;

    out.playMean = mean(boot, R.play);
    out.playLit = lit(boot, R.play, 0.10);
    // viewmodel: the sky frame has no world, so any ink is the weapon
    out.inkL = scan(sky, R.leftGun, ink).n;
    out.inkR = scan(sky, R.rightGun, ink).n;
    // flashes: hot AND new relative to the idle frame of the same view
    // window around each muzzle, as reported by the viewmodel itself
    const muzzles = st.viewmodelMuzzles();
    out.muzzles = muzzles;
    const win = 70;
    out.flashL = { window: 0 };
    out.flashR = { window: 0 };
    const winMean = (frame, m, r) => {
      const bx = Math.round(m.x), by = Math.round(m.y);
      let sum = 0, k = 0;
      for (let y = by - r; y <= by + r; y++) for (let x = bx - r; x <= bx + r; x++) {
        if (x < 0 || y < 0 || x >= w || y >= h) continue;
        sum += lum(at(frame, x, y)); k++;
      }
      return k ? sum / k : 0;
    };
    out.muzzleMean = {};
    const winPeak = (frame, m, r) => {
      const bx = Math.round(m.x), by = Math.round(m.y);
      let peak = 0;
      for (let y = by - r; y <= by + r; y++) for (let x = bx - r; x <= bx + r; x++) {
        if (x < 0 || y < 0 || x >= w || y >= h) continue;
        const l = lum(at(frame, x, y));
        if (l > peak) peak = l;
      }
      return peak;
    };
    for (const m of muzzles) {
      out.muzzleMean[m.side] = {
        idle: winMean(sky, m, 26), fire: winMean(skyFire, m, 26),
        idlePeak: winPeak(sky, m, 26), firePeak: winPeak(skyFire, m, 26),
      };
    }
    for (const m of muzzles) {
      const r = [Math.round(m.x) - win, Math.round(m.x) + win,
                 Math.round(m.y) - win, Math.round(m.y) + win];
      const res = scan(skyFire, r, hot, sky, 20);
      res.window = win; res.at = [Math.round(m.x), Math.round(m.y)];
      if (m.side === "left") out.flashL = res; else out.flashR = res;
    }
    out.hotStatic = scan(boot, R.play, hot).n;                     // bright pixels already in the idle frame
    // tracers: new blue-dominant pixels
    out.tracerIdle = scan(boot, R.play, tracer).n;
    out.tracerFire = scan(fire, R.play, tracer, boot, 20).n;
    // frame-to-frame movement of the world
    let diff = 0, tot = 0;
    const { x0, x1, y0, y1 } = rect(R.play);
    for (let y = y0; y < y1; y += 4) for (let x = x0; x < x1; x += 4) {
      tot++; if (changed(boot, moved, x, y, 12)) diff++;
    }
    out.moveFrac = diff / Math.max(1, tot);
    return out;
  }, {
    R,
    states: [
      ["boot", "st.live.paused = true; st.aim(0, 0);"],
      ["fire", `const l = st.live.weapons.left, r = st.live.weapons.right;
        l.cooldown = 0; r.cooldown = 0; st.fire("l"); st.fire("r"); st.aim(0, 0);`],
      // The sim is paused during capture, so state carries forward between
      // frames: the flash and tracers from the "fire" state are still live here
      // unless they are cleared explicitly. That is not a detail - leaving them
      // in made the idle sky frame peak at 1.00 luminance and the brightening
      // test read 1.00 -> 1.00.
      ["sky", `st.setViewmodelEnabled(true); st.live.weapons.left.flash = 0;
        st.live.weapons.right.flash = 0; st.live.tracers = []; st.aim(0, 1.35);`],
      ["skyNoVm", `st.setViewmodelEnabled(false); st.live.weapons.left.flash = 0;
        st.live.weapons.right.flash = 0; st.live.tracers = []; st.aim(0, 1.35);`],
      // firing against the sky: the only lit thing in the frame is the weapon and
      // its flash, so muzzle windows measure the flash rather than the in-world
      // RTT screen that sits at the same screen position in the alley view
      ["skyFire", `st.setViewmodelEnabled(true); st.aim(0, 1.35);
        const l = st.live.weapons.left, r = st.live.weapons.right;
        l.cooldown = 0; r.cooldown = 0; st.fire("l"); st.fire("r");`],
      ["moved", "st.aim(0.05, 0); st.teleport(-6.0, 0, -2.0); st.aim(2.5, -0.05);"],
    ],
  });

  // screenshots for human eyes (never used for the assertions)
  const shots = [];
  for (const [name, setup] of [
    ["frame_boot.png", "st.live.paused = true; st.aim(0, 0);"],
    ["frame_fire.png", `const l = st.live.weapons.left, r = st.live.weapons.right;
      l.cooldown = 0; r.cooldown = 0; st.fire("l"); st.fire("r"); st.aim(0, 0);`],
    ["frame_sky.png", "st.aim(0, 1.35);"],
    ["frame_moved.png", "st.aim(0.05, 0); st.teleport(-6.0, 0, -2.0); st.aim(2.5, -0.05);"],
  ]) {
    await page.evaluate((s) => { const st = window.__studio; new Function("st", s)(st); st.draw(); }, setup);
    await page.waitForTimeout(80);
    await page.locator("#gl").screenshot({ path: path.join(OUT, name) });
    shots.push(name);
  }

  // --- WS-7: the ~ console through real key presses ---
  await page.evaluate(() => { window.__studio.live.paused = false; });
  await page.keyboard.press("Backquote");
  await page.waitForTimeout(120);
  await page.keyboard.type("set_heat 4");
  await page.keyboard.press("Enter");
  await page.keyboard.type("god");
  await page.keyboard.press("Enter");
  await page.keyboard.type("warp 9");
  await page.keyboard.press("Enter");
  await page.waitForTimeout(150);
  const con = await page.evaluate(() => {
    const st = window.__studio, box = document.getElementById("devConsole"), r = box.getBoundingClientRect();
    const inp = document.getElementById("devInput");
    return { open: st.dev.state.open, visible: getComputedStyle(box).display !== "none" && r.height > 80,
      focused: document.activeElement === inp, value: inp.value, god: st.dev.state.god, heat: st.live.heat,
      commands: st.dev.state.commands, log: st.dev.state.log.slice(-6).map((l) => l.text || String(l)),
      rect: [r.left, r.top, r.width, r.height] };
  });
  const conShot = decodePng(await page.screenshot({ path: path.join(OUT, "frame_console.png") }));
  await page.keyboard.press("Backquote");
  await page.waitForTimeout(100);
  const conClosed = await page.evaluate(() => !window.__studio.dev.state.open);
  shots.push("frame_disclaimer.png", "frame_console.png");

  // HUD canvas: read the 2D canvas itself, not the composited page
  const hud = await page.evaluate(() => {
    const c = document.getElementById("hud");
    const ctx = c.getContext("2d");
    const d = ctx.getImageData(0, 0, c.width, c.height).data;
    const lum = (r, g, b) => (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255;
    let chip = 0, glyph = 0;
    // the weapon / HP rows sit on the bottom edge in play and just above the
    // studio's bottom panel while the panels show, so scan the lower-left area
    for (let y = Math.floor(c.height * 0.55); y < c.height - 5; y++)
      for (let x = 10; x < Math.min(330, c.width); x++) {
        const i = (y * c.width + x) * 4;
        const l = lum(d[i], d[i + 1], d[i + 2]);
        if (l < 0.12) chip++;
        if (l > 0.45) glyph++;
      }
    return { w: c.width, h: c.height, chip, glyph };
  });

  // --- WS-7: --trailer (the runtime opens the studio with #trailer) ---
  const tpage = await browser.newPage({ viewport: { width: 1280, height: 720 } });
  tpage.setDefaultTimeout(120000);
  tpage.on("pageerror", (e) => errors.push("trailer: " + e.message));
  await page.close();                    // a background tab gets no animation frames
  await tpage.bringToFront();
  // The card holds 3.2 s of page time, and on a loaded software-GL box
  // waitForFunction can see __studioReady seconds after it flipped (the card
  // was sometimes already cut). So the boot state is read inside the page, at
  // the moment the studio sets __studioReady, by a setter installed before
  // any page script runs (it survives trailer.html's forward).
  await tpage.addInitScript(() => {
    let ready = false;
    Object.defineProperty(window, "__studioReady", {
      configurable: true,
      get() { return ready; },
      set(v) {
        if (v === true && !ready) {
          try {
            const st = window.__studio;
            window.__trailerAtReady = { on: st.trailer.on, shown: st.bootGate.state.shown,
              cls: document.getElementById("app").classList.contains("trailer"), holdLeft: st.trailer.holdLeft };
          } catch (e) { window.__trailerAtReady = { error: String(e) }; }
        }
        ready = v;
      },
    });
  });
  // through viewer/trailer.html, the page `gridfall_runtime --game --trailer` opens
  const fwd = path.join(path.dirname(target), "trailer.html");
  await tpage.goto("file://" + (fs.existsSync(fwd) ? fwd : target + "#trailer"));
  await tpage.waitForFunction("window.__studioReady === true", { timeout: 30000 });
  const trUrl = tpage.url();
  const tr0 = await tpage.evaluate(() => window.__trailerAtReady || { missing: "the __studioReady setter never ran" });
  await tpage.waitForFunction("window.__studio.bootGate.state.shown === false", { timeout: 8000 }).catch(() => {});
  await tpage.waitForTimeout(400);
  const tr1 = await tpage.evaluate(() => {
    const st = window.__studio, lb = document.getElementById("lbTop").getBoundingClientRect();
    return { shown: st.bootGate.state.shown, via: st.bootGate.state.via, floor: st.audio.state.drillFloor,
      drill: st.audio.state.drill, letterbox: lb.height, ticks: st.live.ticks };
  });
  await tpage.screenshot({ path: path.join(OUT, "frame_trailer.png") });
  shots.push("frame_trailer.png");
  await tpage.close();

  // --- WS-8: the photoreal renderer (#photo forces it on a software rasteriser) ---
  // Every frame is drawn and read inside one evaluate with the presentation
  // clock frozen, so two identical setups give identical pixels (asserted) and
  // each feature toggle is measured against an exact reference, not noise.
  const ppage = await browser.newPage({ viewport: { width: 1280, height: 720 } });
  ppage.setDefaultTimeout(120000);
  ppage.on("pageerror", (e) => errors.push("photo: " + e.message));
  await ppage.bringToFront();
  await ppage.goto("file://" + target + "#photo");
  await ppage.waitForFunction("window.__studioReady === true", { timeout: 60000 });
  await ppage.evaluate(() => window.__studio.bootGate.cut());
  await ppage.waitForTimeout(600);
  // evidence at full resolution first, before the measurement fires at anyone
  // (never used for the assertions)
  await ppage.evaluate(() => {
    const st = window.__studio, P = st.photo;
    // a fixed starting scene: reset the seeded sim and play exactly one second
    // inside this evaluate (no rAF frame can interleave), then pause
    st.liveReset(); st.live.paused = false;
    for (let i = 0; i < 30; i++) { st.tick(1 / 30); P.characters(); }
    st.live.paused = true; P.quality("fixed"); P.scale(1); P.freeze(12.5);
    const a = st.live.agents[0];
    st.teleport(a.pos[0] + 2.2 * Math.sin(0.4), 0, a.pos[2] + 2.2 * Math.cos(0.4)); st.aim(0.4 + Math.PI, -0.12);
    st.draw();
  });
  await ppage.waitForTimeout(200);
  await ppage.locator("#gl").screenshot({ path: path.join(OUT, "frame_photo.png"), timeout: 120000 });
  await ppage.evaluate(() => { const st = window.__studio; st.teleport(0, 0, 8); st.aim(Math.PI, -0.08); st.draw(); });
  await ppage.waitForTimeout(200);
  await ppage.locator("#gl").screenshot({ path: path.join(OUT, "frame_photo_alley.png"), timeout: 120000 });
  shots.push("frame_photo.png", "frame_photo_alley.png");
  const PH = await ppage.evaluate(() => {
    const st = window.__studio, P = st.photo;
    const cv = document.getElementById("gl"), gl = cv.getContext("webgl2");
    const w = cv.width, h = cv.height;
    const out = { boot: P.state() };
    st.liveReset(); st.live.paused = false;
    for (let i = 0; i < 30; i++) { st.tick(1 / 30); P.characters(); }
    st.live.paused = true;
    P.quality("fixed"); P.scale(0.5); P.freeze(12.5);
    const a = st.live.agents[0];
    st.teleport(a.pos[0] + 2.2 * Math.sin(0.4), 0, a.pos[2] + 2.2 * Math.cos(0.4)); st.aim(0.4 + Math.PI, -0.12);
    st.live.weapons.left.flash = 0; st.live.weapons.right.flash = 0; st.live.tracers = [];
    const T = P.toggles(), L = P.look();
    const grab = () => { st.draw(); const b = new Uint8Array(w * h * 4); gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, b); return b; };
    const lum = (b, i) => (0.2126 * b[i] + 0.7152 * b[i + 1] + 0.0722 * b[i + 2]) / 255;
    const stats = (b) => {
      let s = 0, clip = 0, black = 0, n = 0;
      for (let i = 0; i < b.length; i += 8) {
        const l = lum(b, i); s += l; n++;
        if (b[i] > 250 && b[i + 1] > 250 && b[i + 2] > 250) clip++;
        if (l < 0.012) black++;
      }
      return { mean: s / n, clip: clip / n, black: black / n };
    };
    const diff = (x, y, thr, mask, invert) => {
      let n = 0, k = 0, s = 0;
      for (let p = 0; p < w * h; p++) {
        if (mask && !mask[p] !== !!invert) continue;
        const i = p * 4; n++;
        const d = Math.max(Math.abs(x[i] - y[i]), Math.abs(x[i + 1] - y[i + 1]), Math.abs(x[i + 2] - y[i + 2]));
        s += Math.abs(lum(x, i) - lum(y, i));
        if (d > thr) k++;
      }
      return { frac: k / Math.max(1, n), mean: s / Math.max(1, n), n };
    };
    let t0 = performance.now();
    grab();                                   // first frame at this size compiles the pipeline
    out.warmMs = performance.now() - t0;
    t0 = performance.now();
    const base = grab();
    out.frameMs = performance.now() - t0;
    out.stats = P.state().stats;
    out.repeat = diff(base, grab(), 0);
    out.base = stats(base);
    out.toggles = {};
    for (const k of ["ibl", "detail", "bloom", "characters", "rain", "fxaa", "ssao", "normalMaps"]) {
      T[k] = false; out.toggles[k] = diff(base, grab(), 6); T[k] = true;
    }
    // shadows: the night key (moonlight) is deliberately dim, so the pass is
    // measured under a 25x key; the pass itself is the same either way
    const sun = L.sunCol.slice();
    L.sunCol = sun.map((v) => v * 25);
    const sOn = grab(); T.shadows = false; const sOff = grab(); T.shadows = true;
    L.sunCol = sun;
    out.toggles.shadows = diff(sOn, sOff, 6);
    // skinned animation: where the characters are, time moves them; elsewhere
    // (static world, frozen clock) nothing moves
    T.rain = false;
    const a0 = grab(); T.characters = false; const a0n = grab(); T.characters = true;
    const mask = new Uint8Array(w * h);
    let mn = 0;
    for (let p = 0; p < w * h; p++) {
      const i = p * 4;
      if (Math.max(Math.abs(a0[i] - a0n[i]), Math.abs(a0[i + 1] - a0n[i + 1]), Math.abs(a0[i + 2] - a0n[i + 2])) > 10) { mask[p] = 1; mn++; }
    }
    // GPU skinning itself: the same frame with the bone palette ignored (bind
    // pose). Both footprints are measured, so the check is two-sided: a palette
    // that is never applied gives no difference, and a palette that collapses or
    // explodes the bodies gives a footprint far from the bind pose's
    T.skinning = false; const aBind = grab(); T.skinning = true;
    const both = mask.slice();
    let bindPx = 0;
    for (let p = 0; p < w * h; p++) {
      const i = p * 4;
      if (Math.max(Math.abs(aBind[i] - a0n[i]), Math.abs(aBind[i + 1] - a0n[i + 1]), Math.abs(aBind[i + 2] - a0n[i + 2])) > 10) { bindPx++; both[p] = 1; }
    }
    out.skinDiff = diff(a0, aBind, 10, both, false);
    out.skinMask = { posed: mn, bind: bindPx, ratio: mn / Math.max(1, bindPx) };
    const before = P.characters().map((c) => c.anim && c.anim.phase);
    st.live.paused = false; for (let i = 0; i < 12; i++) st.tick(1 / 30); st.live.paused = true;
    const after = P.characters().map((c) => c.anim && c.anim.phase);
    const a1 = grab(); T.characters = false; const a1n = grab(); T.characters = true;
    for (let p = 0; p < w * h; p++) {          // footprint after the move joins the mask
      const i = p * 4;
      if (!mask[p] && Math.max(Math.abs(a1[i] - a1n[i]), Math.abs(a1[i + 1] - a1n[i + 1]), Math.abs(a1[i + 2] - a1n[i + 2])) > 10) { mask[p] = 1; mn++; }
    }
    T.rain = true;
    out.charPx = mn;
    out.animIn = diff(a0, a1, 10, mask, false);
    // the "static world" excludes a 3 px rim around the characters: their
    // shadow, AO and bloom spill legitimately move with them
    const dil = new Uint8Array(w * h);
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
      if (!mask[y * w + x]) continue;
      for (let dy = -3; dy <= 3; dy++) {
        const yy = y + dy;
        if (yy < 0 || yy >= h) continue;
        for (let dx = -3; dx <= 3; dx++) { const xx = x + dx; if (xx >= 0 && xx < w) dil[yy * w + xx] = 1; }
      }
    }
    out.animOut = diff(a0, a1, 10, dil, true);
    out.phases = { before: before.slice(0, 7), after: after.slice(0, 7) };
    // viewmodel and the muzzle flash at the muzzle the viewmodel reports
    st.setViewmodelEnabled(false); const nv = grab(); st.setViewmodelEnabled(true); const vm = grab();
    out.viewmodel = diff(nv, vm, 8);
    const mz = st.viewmodelMuzzles();
    const win = (b, m) => {
      let pk = 0, sum = 0, n = 0;
      for (let y = Math.max(0, Math.round(m.y) - 30); y < Math.min(h, Math.round(m.y) + 30); y++)
        for (let x = Math.max(0, Math.round(m.x) - 30); x < Math.min(w, Math.round(m.x) + 30); x++) {
          const l = lum(b, ((h - 1 - y) * w + x) * 4); pk = Math.max(pk, l); sum += l; n++;
        }
      return { peak: pk, mean: sum / n };
    };
    const lw = st.live.weapons.left, rw = st.live.weapons.right;
    lw.cooldown = 0; rw.cooldown = 0; st.fire("l"); st.fire("r");
    const fire = grab();
    out.muzzles = mz.map((m) => ({ side: m.side, x: Math.round(m.x), y: Math.round(m.y), idle: win(vm, m), fire: win(fire, m) }));
    out.fire = stats(fire);
    out.fireDiff = diff(vm, fire, 6);
    lw.flash = 0; rw.flash = 0; st.live.tracers = [];
    return out;
  });
  // Kira's stand-in, seen by the replay's free camera from in front of her
  // (never from her own eyes): evidence frame first, then the measurement
  const kiraView = () => {
    const st = window.__studio, P = st.photo;
    st.setLiveMode(false); st.state.playing = false; st.state.follow = false;
    st.setSample(96);
    const smp = window.__GRIDFALL_TRACE__.samples[96], p = smp.p;
    st.cam.pos[0] = p[0] + 3; st.cam.pos[1] = p[1] + 1.6; st.cam.pos[2] = p[2];
    const k = P.characters().find((c) => c.model === "kira");
    const yaw = k ? k.yaw : 0;
    st.cam.pos[0] = p[0] + 2.6 * Math.sin(yaw); st.cam.pos[1] = p[1] + 1.45; st.cam.pos[2] = p[2] + 2.6 * Math.cos(yaw);
    st.cam.yaw = Math.atan2(p[0] - st.cam.pos[0], p[2] - st.cam.pos[2]); st.cam.pitch = -0.12;
    return { sample: 96, yaw, found: !!k };
  };
  await ppage.evaluate(`(${kiraView.toString()})(); window.__studio.photo.scale(1); window.__studio.draw();`);
  await ppage.waitForTimeout(200);
  await ppage.locator("#gl").screenshot({ path: path.join(OUT, "frame_photo_kira.png"), timeout: 120000 });
  shots.push("frame_photo_kira.png");
  PH.kira = await ppage.evaluate(`(() => {
    const view = (${kiraView.toString()})();
    const st = window.__studio, P = st.photo;
    const cv = document.getElementById("gl"), gl = cv.getContext("webgl2");
    const w = cv.width, h = cv.height;
    P.scale(0.5);
    const grab = () => { st.draw(); const b = new Uint8Array(w * h * 4); gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, b); return b; };
    grab();
    const withK = grab(), stK = P.state().stats;
    P.kira(false); const noK = grab(); P.kira(true);
    let k = 0;
    for (let i = 0; i < withK.length; i += 4)
      if (Math.max(Math.abs(withK[i] - noK[i]), Math.abs(withK[i + 1] - noK[i + 1]), Math.abs(withK[i + 2] - noK[i + 2])) > 10) k++;
    // her own eyes: the follow camera puts the eye at her head, so no body
    st.state.follow = true; for (let i = 0; i < 80; i++) st.tick(1 / 60); st.state.playing = false;
    st.draw();
    const own = P.state().stats;
    return Object.assign(view, { frac: k / (w * h), drawn: (stK.models || {}).kira || 0, ownEyes: (own.models || {}).kira || 0 });
  })()`);
  await ppage.close();

  await browser.close();
  if (errors.length) { console.log("FAIL render: page errors: " + errors.join(" | ")); process.exit(1); }

  // --- assertions ---------------------------------------------------------
  if (stats.instances < 300 || stats.drawCalls < 6) {
    fail(`expected >=300 instances and >=6 draws, got ${stats.instances} / ${stats.drawCalls}`);
  } else ok(`draw stats: ${stats.drawCalls} calls, ${stats.instances} instances (tick 0)`);

  if (stats.err !== 0) fail("gl.getError() is " + stats.err + " after boot");
  if (stats.attrs !== 5 || stats.divisors.some((d) => d !== 1)) {
    fail(`instanced VAO: ${stats.attrs} attributes, divisors ${JSON.stringify(stats.divisors)}`);
  } else ok(`instanced VAO: ${stats.attrs} vec4 attributes, stride ${stats.stride} B, divisor 1 each`);

  if (M.playMean > 0.06 && M.playLit > 0.30) {
    ok(`frame is not black: playfield mean luminance ${M.playMean.toFixed(3)}, `
      + `${Math.round(M.playLit * 100)}% above 0.10`);
  } else fail(`blank viewport: mean luminance ${M.playMean.toFixed(3)}, lit ${M.playLit.toFixed(2)}`);

  if (M.moveFrac > 0.25) {
    ok(`instanced world responds to the camera: ${Math.round(M.moveFrac * 100)}% of the playfield changes after a move`);
  } else fail(`playfield barely changed after moving (${(M.moveFrac * 100).toFixed(1)}%): the instanced world is not rasterising, or the frame is stuck`);

  if (M.vmLeft > 800 && M.vmRight > 800) {
    ok(`dual-wield viewmodel measured against a viewmodel-free frame: ${M.vmPx} px `
      + `(${M.vmLeft} left hand, ${M.vmRight} right hand)`);
  } else fail(`viewmodel missing: only ${M.vmLeft} / ${M.vmRight} px differ from a `
    + `viewmodel-free render (need >800 per hand)`);

  const flashTotal = M.flashL.n + M.flashR.n;
  if (flashTotal > 150) {
    ok(`muzzle flash: ${flashTotal} self-illuminated px inside the muzzle windows `
      + `(${M.flashL.n} left, ${M.flashR.n} right)`);
  } else fail(`no muzzle flash at the reported muzzle positions: ${M.flashL.n} left, `
    + `${M.flashR.n} right (static bright px in frame: ${M.hotStatic})`);

  // The flash has to be AT the muzzle the viewmodel reports. This is the check
  // that catches the barrel being built on the wrong side of the eye: the light
  // then lands somewhere else entirely (or covers the whole screen).
  const bx = Math.round(M.muzzles[0].x), by = Math.round(M.muzzles[0].y);
  const rx = Math.round(M.muzzles[1].x), ry = Math.round(M.muzzles[1].y);
  console.log(`muzzles       left (${bx},${by})  right (${rx},${ry})  window +-${M.flashL.window} px`);
  for (const [hand, r] of [["left", M.flashL], ["right", M.flashR]]) {
    if (!r.n) { fail(`the ${hand} hand produced no flash pixels`); continue; }
    const mm = M.muzzleMean[hand];
    // The shotgun's rail is already near 0.75 luminance under the visor lamp, so
    // the law cannot demand a huge absolute jump - it demands the window reach
    // full brightness AND get brighter. With no flash at all the two peaks are
    // identical and the second condition fails.
    if (mm.firePeak > 0.95 && mm.firePeak - mm.idlePeak > 0.12) {
      ok(`${hand} muzzle window lights up on fire: peak ${mm.idlePeak.toFixed(2)} -> `
        + `${mm.firePeak.toFixed(2)} luminance, mean ${mm.idle.toFixed(3)} -> ${mm.fire.toFixed(3)}`);
    } else fail(`${hand} muzzle window does not light up: peak ${mm.idlePeak.toFixed(2)} -> `
      + `${mm.firePeak.toFixed(2)} (need >0.95 peak and a >0.12 jump)`);
    const d = Math.hypot(r.cx - r.at[0], r.cy - r.at[1]);
    if (d < 45) ok(`${hand} hand flash is centred on its muzzle: ${r.n} px, centroid `
      + `${d.toFixed(0)} px from (${r.at.join(",")})`);
    else fail(`${hand} hand flash centroid is ${d.toFixed(0)} px from the muzzle it claims: `
      + `the flash is not where the weapon is`);
  }

  if (M.tracerFire > 150 && M.tracerFire > M.tracerIdle * 3) {
    ok(`tracers drawn on fire: ${M.tracerFire} new px firing vs ${M.tracerIdle} idle`);
  } else fail(`tracers missing: ${M.tracerFire} new px firing, ${M.tracerIdle} idle`);

  if (hud.chip > 800 && hud.glyph > 40) {
    ok(`2D HUD drawn over the viewport: ${hud.chip} chip px, ${hud.glyph} glyph px`);
  } else fail(`no 2D HUD in the bottom-left: ${hud.chip} chip px, ${hud.glyph} glyph px`);

  if (stats.hp !== 100 || stats.overcharge !== 0) {
    fail(`HUD state on boot: HP ${stats.hp}, overcharge ${stats.overcharge}`);
  } else ok("HUD state on boot: HP 100 / overcharge 0");

  // --- WS-7 assertions ---------------------------------------------------
  const warn = ["RATED M", "CONTENT DISCLAIMER", "INTENSE TACTICAL VIOLENCE", "CLOSE-QUARTERS EXECUTIONS",
    "LAW-ENFORCEMENT CONTAINMENT"].filter((w) => !gateDom.text.toUpperCase().includes(w));
  if (!gateDom.shown || gateDom.display === "none" || gateDom.onTop !== 5 || gateDom.w < 1280 || gateDom.h < 720)
    fail(`disclaimer not covering the screen at boot: display ${gateDom.display}, ${gateDom.onTop}/5 hit-test points, ${gateDom.w}x${gateDom.h}`);
  else if (warn.length) fail("disclaimer text is missing: " + warn.join(", "));
  else if (gatePx.crimson < 4000 || gatePx.dark < gatePx.total * 0.6)
    fail(`disclaimer pixels: ${gatePx.crimson} crimson px, ${Math.round(100 * gatePx.dark / gatePx.total)}% black`);
  else if (ticksBehind !== 0) fail(`the world ran ${ticksBehind} ticks behind the disclaimer`);
  else ok(`disclaimer at boot: full-screen (5/5 hit tests), all five warnings, ${gatePx.crimson} crimson RATED M px, `
    + `${Math.round(100 * gatePx.dark / gatePx.total)}% black, world held behind it`);
  if (gateAfter.shown || gateAfter.display !== "none" || gateAfter.via !== "click" || !gateAfter.live || !gateAfter.camHit)
    fail(`a real click did not cut into the game: ${JSON.stringify(gateAfter)}`);
  else if (cutCrimson > 400) fail(`the RATED M band is still on screen after the cut (${cutCrimson} px)`);
  else ok(`a real mouse click hard-cuts into play: card gone (${cutCrimson} crimson px left), ${gateAfter.top} on top, camera hitstop armed`);

  const want = ["set_heat 4", "god", "unknown command 'warp'"];
  const logText = con.log.join(" | ");
  const conCrimson = countPx(conShot, [Math.round(con.rect[0]), Math.round(con.rect[0] + con.rect[2]), Math.round(con.rect[1]), Math.round(con.rect[1] + con.rect[3])], (r, g, b) => r + g + b > 300);
  if (!con.open || !con.visible || !con.focused) fail(`~ did not open a focused console: ${JSON.stringify(con)}`);
  else if (!con.god || !(Math.abs(con.heat - 4) < 0.05) || want.some((w) => !logText.includes(w)))
    fail(`console typing: god ${con.god}, heat ${con.heat}, log ${logText}`);
  else if (con.value.includes("`")) fail("the ~ key leaked into the console input");
  else if (!conClosed) fail("~ did not close the console");
  else ok(`~ console from real key presses: set_heat 4 + god applied, 'warp 9' refused, ${conCrimson} lit glyph px, ~ closes it`);

  if (!/grided_studio\.html#trailer$/.test(trUrl)) fail(`trailer.html did not forward to the packed game: ${trUrl}`);
  else if (!tr0.on || !tr0.shown || !tr0.cls) fail(`#trailer was not detected at boot: ${JSON.stringify(tr0)}`);
  else if (tr1.shown || tr1.via !== "trailer") fail(`trailer mode did not cut by itself: ${JSON.stringify(tr1)}`);
  else if (tr1.letterbox < 40) fail(`trailer letterbox missing (${tr1.letterbox} px)`);
  else if (tr1.drill === true && tr1.floor !== 3) fail(`trailer did not floor the drill at tier 3 (${tr1.floor})`);
  else ok(`--trailer: trailer.html forwards to #trailer, card held then cut on its own, ${Math.round(tr1.letterbox)} px letterbox, drill ${tr1.drill ? "floored at tier 3" : "off (no audio device)"}, ${tr1.ticks} ticks played`);

  // --- WS-8 assertions ---------------------------------------------------
  if (photoBoot.software && photoBoot.active) fail("software rasteriser booted into the photoreal path (it is the slow path there)");
  else if (!photoBoot.ok) fail(`photoreal renderer failed to initialise: ${photoBoot.reason}`);
  else ok(`renderer choice: ${photoBoot.software ? "software rasteriser -> legacy forward renderer by default (the checks above ran on it)" : "GPU -> photoreal by default"}, photoreal ready with ${photoBoot.models.join("/")}`);
  const ps = PH.stats || { passes: [] };
  if (!PH.boot.active) fail(`#photo did not start the photoreal path: ${PH.boot.reason}`);
  else if (!["shadow", "ssao", "rain", "viewmodel", "hdr", "bloom", "post"].every((x) => ps.passes.includes(x)))
    fail(`photoreal frame skipped passes: ${ps.passes.join(",")}`);
  else ok(`#photo: ${ps.passes.join(" > ")} at ${ps.size.join("x")} -> ${ps.out.join("x")}, ${ps.draws} draws, ` +
          `${Math.round(ps.tris / 1000)}k tris, ${ps.lights} lights, ${ps.characters} skinned characters ` +
          `(${Math.round(PH.frameMs)} ms/frame on SwiftShader, first frame ${Math.round(PH.warmMs)} ms)`);
  if (PH.repeat.frac !== 0) fail(`two identical photoreal frames differ in ${(PH.repeat.frac * 100).toFixed(2)}% of pixels (frozen clock not honoured)`);
  else ok("photoreal frames are reproducible: frozen presentation clock, identical setups give identical pixels");
  if (PH.base.mean < 0.04 || PH.base.mean > 0.6 || PH.base.clip > 0.02 || PH.base.black > 0.5)
    fail(`photoreal exposure: mean ${PH.base.mean.toFixed(3)}, ${(PH.base.clip * 100).toFixed(1)}% clipped, ${(PH.base.black * 100).toFixed(1)}% black`);
  else ok(`photoreal exposure: mean luminance ${PH.base.mean.toFixed(3)}, ${(PH.base.clip * 100).toFixed(2)}% clipped, ${(PH.base.black * 100).toFixed(1)}% black`);
  const need = { ibl: 0.08, detail: 0.10, bloom: 0.03, characters: 0.01, rain: 0.005, fxaa: 0.004, ssao: 0.004, normalMaps: 0.0015, shadows: 0.01 };
  const weak = Object.entries(need).filter(([k, v]) => !(PH.toggles[k] && PH.toggles[k].frac >= v));
  const tline = Object.keys(need).map((k) => `${k} ${(PH.toggles[k].frac * 100).toFixed(1)}%`).join(", ");
  if (weak.length) fail(`photoreal features that barely reach the pixels: ${weak.map(([k, v]) => `${k} ${(PH.toggles[k].frac * 100).toFixed(2)}% < ${v * 100}%`).join(", ")}`);
  else ok(`every photoreal feature changes the frame when switched off: ${tline}`);
  if (PH.charPx < 2000) fail(`skinned characters cover only ${PH.charPx} px of the near-guard view`);
  else if (PH.animIn.frac < 0.005 || PH.animOut.frac > 0.0005)
    fail(`skeletal animation: ${(PH.animIn.frac * 100).toFixed(2)}% of character px moved in 0.4 s, ${(PH.animOut.frac * 100).toFixed(3)}% of the static world moved`);
  else ok(`skinned characters animate: ${PH.charPx} character px, ${(PH.animIn.frac * 100).toFixed(1)}% of them change over 0.4 s of play while ${(PH.animOut.frac * 100).toFixed(3)}% of the static world does`);
  // measured 21 % on SwiftShader; a broken palette (bind pose) gives 0
  // at least 8% of the pixels either pose covers must change, and the posed
  // footprint must stay within 0.6-1.6x the bind pose's (same bodies, other pose)
  const sm = PH.skinMask || { ratio: NaN };
  if (!(PH.skinDiff && PH.skinDiff.frac >= 0.08))
    fail(`GPU skinning barely shows: posed vs bind pose differ in ${PH.skinDiff ? (PH.skinDiff.frac * 100).toFixed(1) : "?"}% of character px`);
  else if (!(sm.ratio >= 0.6 && sm.ratio <= 1.6))
    fail(`GPU skinning distorts the bodies: posed footprint ${sm.posed} px vs bind pose ${sm.bind} px (ratio ${Number(sm.ratio).toFixed(2)}, want 0.6-1.6)`);
  else ok(`GPU skinning: posed vs bind pose differ in ${(PH.skinDiff.frac * 100).toFixed(1)}% of the px either covers; footprints ${sm.posed} vs ${sm.bind} px (ratio ${sm.ratio.toFixed(2)})`);
  if (!PH.phases.after.some((ph, i) => ph - PH.phases.before[i] > 0.1))
    fail(`locomotion phases did not advance over 0.4 s of play: ${JSON.stringify(PH.phases)}`);
  const K = PH.kira || {};
  if (!K.found || K.drawn !== 1) fail(`Kira's stand-in is not drawn for the replay's free camera (sample ${K.sample})`);
  else if (K.frac < 0.01) fail(`Kira's stand-in covers only ${(K.frac * 100).toFixed(2)}% of the frame at 2.6 m`);
  else if (K.ownEyes !== 0) fail("Kira's stand-in is drawn from her own eyes (first-person rule)");
  else ok(`Kira's stand-in: ${(K.frac * 100).toFixed(1)}% of the frame from the free camera at 2.6 m, absent from her own eyes`);
  if (PH.viewmodel.frac < 0.02) fail(`photoreal viewmodel: only ${(PH.viewmodel.frac * 100).toFixed(2)}% of pixels differ with it hidden`);
  else ok(`photoreal viewmodel: ${(PH.viewmodel.frac * 100).toFixed(1)}% of the frame is the dual-wield weapons`);
  for (const m of PH.muzzles) {
    if (!(m.fire.peak > 0.95 && m.fire.mean - m.idle.mean > 0.1))
      fail(`photoreal ${m.side} muzzle window does not light up: peak ${m.idle.peak.toFixed(2)} -> ${m.fire.peak.toFixed(2)}, mean ${m.idle.mean.toFixed(2)} -> ${m.fire.mean.toFixed(2)}`);
    else ok(`photoreal ${m.side} muzzle flash at (${m.x},${m.y}): window mean ${m.idle.mean.toFixed(2)} -> ${m.fire.mean.toFixed(2)}, peak ${m.fire.peak.toFixed(2)}`);
  }
  if (PH.fire.clip > 0.08 || PH.fireDiff.mean > 0.15)
    fail(`the muzzle flash washes out the frame: ${(PH.fire.clip * 100).toFixed(1)}% clipped, mean luminance +${PH.fireDiff.mean.toFixed(3)}`);
  else ok(`muzzle flash lights the scene without washing it out: ${(PH.fire.clip * 100).toFixed(1)}% clipped, mean luminance +${PH.fireDiff.mean.toFixed(3)}`);

  const report = { file: path.relative(process.cwd(), target), info, stats, measured: M, hud, shots,
    ws7: { gateDom: Object.assign({}, gateDom, { text: undefined }), gatePx, gateAfter, cutCrimson, con, tr0, tr1 },
    ws8: { photoBoot, photo: PH } };
  fs.writeFileSync(path.join(OUT, "capture_report.json"), JSON.stringify(report, null, 2));

  console.log();
  if (fails.length) {
    console.log(`FAIL render: ${fails.length} pixel assertion(s) failed`);
    process.exit(1);
  }
  console.log("PASS render: real-browser pixels match the intended image (world, "
    + "dual-wield viewmodel, independent flashes, tracers, HUD, disclaimer, console, trailer, photoreal path)");
})().catch((e) => { console.log("FAIL render: " + (e && e.message ? e.message : e)); process.exit(1); });
