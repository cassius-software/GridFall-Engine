#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_tutorial.js - Level 1 "Recess Rush" in a real browser.
//
//  check_levels.js plays the level in a Node vm with a stub GL. This opens the
//  packed studio in Chromium (ANGLE over SwiftShader, a CPU rasteriser) at
//  #level=recess_rush and checks what a player actually sees:
//
//    - the level boots by URL, with no page errors, past the disclaimer, and
//      the recess clock runs in real time;
//    - every space on the critical path renders real geometry in BOTH
//      renderers: the forward renderer (what a software rasteriser runs, and
//      the P toggle) and the HDR photoreal renderer (what any GPU runs);
//      a frame fails if it is black, burnt out, or one flat colour;
//    - the tutorial HUD (clock, PA line, toasts, pop quiz) is laid out inside
//      the viewport the studio's own panels leave free;
//    - the chalk doodles are drawn on the walls they belong to;
//    - the notebook and the report card show.
//
//  A SwiftShader HDR frame costs ~20-30 s at half resolution, so by default
//  four spaces are rendered in HDR; --full renders all twelve.
//  Screenshots go to docs/evidence/tutorial/ (or --out dir).
//
//      node tools/ci/check_tutorial.js viewer/grided_studio.html [--out dir] [--full]
//  Exit: 0 pass, 1 fail, 2 skip (playwright/chromium absent).
// ===========================================================================
"use strict";
const fs = require("fs");
const path = require("path");

const argv = process.argv.slice(2);
const file = argv[0] && !argv[0].startsWith("--") ? argv[0] : "viewer/grided_studio.html";
const OUT = argv.includes("--out") ? argv[argv.indexOf("--out") + 1] : "docs/evidence/tutorial";
const FULL = argv.includes("--full");
const fails = [];
const ok = (m) => console.log("  ok   " + m);
const fail = (m) => { fails.push(m); console.log("  FAIL " + m); };

// where a player stands in each space, and where she looks (x, y, z, yaw, pitch, lamp on)
const SHOTS = [
  ["01_detention", "detention: the chalkboard says why to hurry", [-47.2, 0, -5.2, 1.15, 0.02, 0], true],
  ["02_crawl", "the corridor: lockers fell, get small", [-44.0, 0, -0.2, 1.5708, -0.03, 0], false],
  ["03_hole", "a hole in the floor: run, then jump", [-35.0, 0, 0.4, 1.5708, -0.18, 0], false],
  ["04_corridor_2f", "first floor: dark is hidden, light is seen", [-14.0, 3.8, 0.6, -1.5708, -0.02, 0], true],
  ["05_library", "the library and the radio operator", [-3.0, 3.8, 3.0, -1.9, -0.05, 0], false],
  ["06_dining", "the dining hall: big posts hold big stuff", [10.25, 0, -2.8, 3.1416, 0.12, 0], false],
  ["07_gym", "the gym, nine metres to the roof", [28.5, 0, 0.0, 1.5708, 0.05, 0], true],
  ["08_boiler", "the boiler room, lamp on", [32.0, -4, -6.0, 1.5708, -0.05, 1], false],
  ["09_shutter", "the fire shutter: some doors are too fast", [39.5, -4, 3.6, 0.0, 0.02, 1], false],
  ["10_yard", "the yard at the bell", [37.0, 0, 21.0, -1.5708, 0.02, 0], false],
  ["11_field", "the exam field: water tower, stands, the helicopter", [-46.0, 0, 30.0, 1.25, 0.05, 0], false],
  ["12_depot", "the bus depot: the staff lot, the garage, the exit gate", [3.0, 0, 34.0, 1.3, 0.02, 0], true],
];

// one frame of the GL canvas: luminance stats (never the composited page)
function frameStats({ at, photo }) {
  const st = window.__studio, L = st.live;
  L.paused = true;
  st.photo.quality("fixed"); st.photo.scale(photo ? 0.5 : 1); st.photo.freeze(12.5);
  st.teleport(at[0], at[1], at[2]);
  L.player.crouch = false;
  st.aim(at[3], at[4]);
  L.headlamp = !!at[5];
  st.level.snapWeather();
  const cv = document.getElementById("gl"), gl = cv.getContext("webgl2");
  const w = cv.width, h = cv.height, px = new Uint8Array(w * h * 4);
  const t0 = performance.now();
  st.draw();
  gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, px);     // waits for the frame: the time is the whole frame
  const ms = performance.now() - t0;
  let sum = 0, n = 0;
  const ls = [], hist = new Set();
  for (let i = 0; i < px.length; i += 4 * 37) {
    const l = (0.2126 * px[i] + 0.7152 * px[i + 1] + 0.0722 * px[i + 2]) / 255;
    sum += l; n++; ls.push(l);
    hist.add((px[i] >> 4) * 256 + (px[i + 1] >> 4) * 16 + (px[i + 2] >> 4));
  }
  ls.sort((a, b) => a - b);
  return { mean: sum / n, p05: ls[Math.floor(n * 0.05)], p95: ls[Math.floor(n * 0.95)], colours: hist.size, ms,
    active: st.photo.state().active };
}

(async () => {
  let chromium;
  try { ({ chromium } = require("playwright")); }
  catch (e) { console.log("SKIP tutorial: playwright is not installed (pixels NOT verified)"); process.exit(2); }
  const target = path.resolve(file);
  if (!fs.existsSync(target)) { console.log("FAIL tutorial: missing " + target); process.exit(1); }
  fs.mkdirSync(OUT, { recursive: true });
  const browser = await chromium.launch({
    args: ["--no-sandbox", "--disable-gpu-sandbox", "--use-gl=angle", "--use-angle=swiftshader",
      "--enable-unsafe-swiftshader", "--allow-file-access-from-files"],
  });
  const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
  const errors = [];
  page.on("pageerror", (e) => errors.push(e.message));
  page.on("console", (m) => { if (m.type() === "error" || /GFLevel|GRIDFALL photoreal/.test(m.text())) errors.push("console: " + m.text()); });

  await page.goto("file://" + target + "#level=recess_rush", { waitUntil: "load" });
  await page.waitForFunction("window.__studioReady === true", { timeout: 60000 });
  const boot = await page.evaluate(() => ({ id: window.__studio.level.id(), photo: window.__studio.photo.state() }));
  if (boot.id === "recess_rush") ok(`#level=recess_rush boots Level 1 (renderer: ${boot.photo.active ? "HDR" : "forward - " + boot.photo.reason})`);
  else fail(`#level=recess_rush booted ${boot.id}`);
  await page.evaluate(() => window.__studio.bootGate.cut());
  await page.waitForTimeout(1500);
  // a software rasteriser can spend over a second on the first live frame, so
  // give the loop up to 15 s to play its first ten ticks before judging the clock
  await page.waitForFunction("window.__studio.live.ticks > 10", { timeout: 15000 }).catch(() => {});

  // the opening seconds as a player sees them: clock, PA, title card (the live loop, unpaused)
  const opening = await page.evaluate(() => ({ tu: window.__studio.tutorial.state(), ticks: window.__studio.live.ticks }));
  if (opening.tu.active && opening.tu.clock < 720 && opening.ticks > 10) ok(`recess clock running in real time (${opening.tu.clock.toFixed(1)} s left after ${opening.ticks} ticks)`);
  else fail(`clock not running: ${JSON.stringify(opening.tu).slice(0, 200)} ticks ${opening.ticks}`);
  await page.screenshot({ path: path.join(OUT, "00_opening.png") });

  // the HUD inside the free viewport: below the top bar, left of the AgentCity panel
  const lay = await page.evaluate(() => {
    const hud = document.getElementById("hud"), w = hud.width, h = hud.height, sc = Math.min(w / 1280, h / 720) || 1;
    const r = (id) => { const e = document.getElementById(id); if (!e) return null; const b = e.getBoundingClientRect(); return b.width ? { top: b.top, bottom: b.bottom, left: b.left, right: b.right } : null; };
    const hb = hud.getBoundingClientRect();
    return { l: window.__studio.tutorial.layout(w, h, sc), top: r("top"), right: r("right"), kx: w / hb.width, ky: h / hb.height, w, h };
  });
  {
    const L = lay.l, topPx = lay.top ? lay.top.bottom * lay.ky : 0, rightPx = lay.right ? lay.right.left * lay.kx : lay.w;
    const clear = L.clockY - 17 > topPx - 1 && L.toast.y > L.captionY + 14 && L.toast.x + L.toast.w <= rightPx + 1 && L.quiz.x + L.quiz.w <= rightPx + 1
      && L.title.y - L.title.half > L.toast.y + L.toast.h;
    (clear ? ok : fail)(`tutorial HUD in the free viewport: clock at y ${L.clockY.toFixed(0)} under the top bar (${topPx.toFixed(0)}), toasts and quiz end at x ${(L.toast.x + L.toast.w).toFixed(0)} before the panel (${rightPx.toFixed(0)}), title card below the toasts (${(L.title.y - L.title.half).toFixed(0)} > ${(L.toast.y + L.toast.h).toFixed(0)})`);
  }

  // from here frames are drawn on demand only: no rAF frame interleaves with a measurement
  await page.evaluate(() => { window.requestAnimationFrame = () => 0; });
  await page.waitForTimeout(200);

  // the forward renderer: every space
  const fwdMs = [];
  for (const [name, label, at] of SHOTS) {
    const r = await page.evaluate(frameStats, { at, photo: false });
    await page.waitForTimeout(40);
    await page.screenshot({ path: path.join(OUT, name + "_forward.png"), timeout: 60000 });
    fwdMs.push(r.ms);
    const good = !r.active && r.mean > 0.05 && r.mean < 0.8 && r.p95 - r.p05 > 0.05 && r.colours > 20;
    (good ? ok : fail)(`forward  ${label}: mean ${r.mean.toFixed(3)}, p05-p95 ${r.p05.toFixed(2)}-${r.p95.toFixed(2)}, ${r.colours} colours, ${r.ms.toFixed(0)} ms`);
  }

  // the HDR renderer (what a GPU runs): four spaces, or all of them with --full
  const on = await page.evaluate(() => window.__studio.photo.set(true));
  if (!on) fail("the HDR renderer did not start: " + JSON.stringify(await page.evaluate(() => window.__studio.photo.state().reason)));
  else {
    const hdrMs = [];
    for (const [name, label, at, key] of SHOTS) {
      if (!FULL && !key) continue;
      const r = await page.evaluate(frameStats, { at, photo: true });
      await page.waitForTimeout(80);
      await page.screenshot({ path: path.join(OUT, name + "_hdr.png"), timeout: 180000 });
      hdrMs.push(r.ms);
      const good = r.active && r.mean > 0.05 && r.mean < 0.8 && r.p95 - r.p05 > 0.03 && r.colours > 15;
      (good ? ok : fail)(`HDR      ${label}: mean ${r.mean.toFixed(3)}, p05-p95 ${r.p05.toFixed(2)}-${r.p95.toFixed(2)}, ${r.colours} colours, ${(r.ms / 1000).toFixed(1)} s`);
    }
    await page.evaluate(() => window.__studio.photo.set(false));
    const med = hdrMs.slice().sort((a, b) => a - b)[Math.floor(hdrMs.length / 2)];
    console.log(`  info HDR frame on SwiftShader (CPU, half resolution): median ${(med / 1000).toFixed(1)} s - a GPU runs this path at frame rate`);
  }

  // chalk on the walls: the detention chalkboard, drawn on the HUD canvas at the board
  const chalk = await page.evaluate(() => {
    const st = window.__studio;
    st.teleport(-47.2, 0, -5.2); st.aim(1.15, 0.02); st.draw();
    const hud = document.getElementById("hud"), c = hud.getContext("2d");
    const vp = window.GFLevel.viewProj(hud.width, hud.height), p = window.GFLevel.project(vp.vp, [-42.15, 1.62, -7.4], hud.width, hud.height);
    if (!p) return { onScreen: false };
    const r = 120, img = c.getImageData(Math.max(0, p[0] - r), Math.max(0, p[1] - r / 2), r * 2, r).data;
    let chalkPx = 0;
    for (let i = 0; i < img.length; i += 4) if (img[i + 3] > 80 && img[i] > 180 && img[i + 1] > 170) chalkPx++;
    return { onScreen: true, at: p.map(Math.round), chalkPx, seen: st.tutorial.state().whys };
  });
  if (chalk.onScreen && chalk.chalkPx > 300) ok(`chalk doodle drawn on the detention board at ${chalk.at} (${chalk.chalkPx} chalk px; notebook whys ${chalk.seen.join(",")})`);
  else fail(`no chalk on the detention board: ${JSON.stringify(chalk)}`);

  // the notebook and the report card
  await page.evaluate(() => { window.__studio.live.paused = false; window.__studio.tutorial.notebook(true); window.__studio.draw(); });
  await page.waitForTimeout(80);
  await page.screenshot({ path: path.join(OUT, "13_notebook.png") });
  await page.evaluate(() => { window.__studio.tutorial.notebook(false); });
  const card = await page.evaluate(() => {
    const st = window.__studio, T = st.tutorial;
    st.teleport(39.5, 0, 23.2); st.live.paused = false; st.simulate(0.2);      // the yard: the bell, the quiz
    T.finish(); st.draw();
    return T.state().report;
  });
  await page.waitForTimeout(80);
  await page.screenshot({ path: path.join(OUT, "14_report_card.png") });
  if (card && card.grade) ok(`report card: ${card.score}/10, ${card.grade}`); else fail("no report card");

  const med = fwdMs.slice().sort((a, b) => a - b)[Math.floor(fwdMs.length / 2)];
  console.log(`  info forward frame on SwiftShader (CPU): median ${med.toFixed(0)} ms, worst ${Math.max(...fwdMs).toFixed(0)} ms`);
  if (errors.length) fail(`page errors: ${errors.slice(0, 5).join(" | ")}`);
  else ok("no page errors or warnings from the level runtime");
  await browser.close();
  console.log(`  screenshots in ${OUT}/`);
  if (fails.length) { console.log(`FAIL tutorial: ${fails.length} check(s)`); process.exit(1); }
  console.log("PASS tutorial: Level 1 renders room by room in both renderers, HUD clear of the panels, chalk, notebook, report card");
})().catch((e) => { console.log("FAIL tutorial: " + (e && e.stack || e)); process.exit(1); });
