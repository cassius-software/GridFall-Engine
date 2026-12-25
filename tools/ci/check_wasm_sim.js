#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_wasm_sim.js - WS-8: the C++ simulation runs in the browser.
//
//  Steps 1-2 run in the hard studio gate (check_studio.js calls this with
//  --node-only); all three run in the real-browser render gate
//  (tools/ci/check_render.sh).
//
//    1. provenance  viewer/sim/gridfall_sim.wasm matches its meta file, and the
//                   meta's source fingerprint matches src/ today (a stale wasm
//                   fails here even without a zig toolchain).
//    2. Node        the wasm *as packed into the studio* runs under the JS WASI
//                   host and reproduces content/golden/rainline.hash, with a
//                   trace and command log byte-identical to the native runtime
//                   (build/trace_rainline.json, build/demo.cmdlog from gate 7).
//    3. Chromium    the studio runs the same wasm in a Web Worker in real
//                   Chromium, gets the golden hash and swaps the computed trace
//                   into the replay viewer.
//
//      node tools/ci/check_wasm_sim.js [viewer/grided_studio.html] [--node-only]
//
//  Exit 0 pass, 1 fail, 2 skip (playwright missing; steps 1-2 passed, the
//  in-browser run was NOT verified).
// ===========================================================================
"use strict";

const fs = require("fs");
const path = require("path");
const crypto = require("crypto");
const { execSync } = require("child_process");

const ROOT = path.resolve(__dirname, "..", "..");
const argv = process.argv.slice(2);
const NODE_ONLY = argv.includes("--node-only");
const file = path.resolve(ROOT, argv.filter((a) => !a.startsWith("--"))[0] || "viewer/grided_studio.html");
let failures = 0;
const fail = (m) => { console.log("FAIL wasm-sim: " + m); failures++; };
const ok = (m) => console.log("  ok   " + m);
const sha = (b) => crypto.createHash("sha256").update(b).digest("hex");

const golden = fs.readFileSync(path.join(ROOT, "content/golden/rainline.hash"), "utf8").trim();

// ---- 1. provenance ---------------------------------------------------------
const meta = JSON.parse(fs.readFileSync(path.join(ROOT, "viewer/sim/gridfall_sim.json"), "utf8"));
const wasmDisk = fs.readFileSync(path.join(ROOT, "viewer/sim/gridfall_sim.wasm"));
if (sha(wasmDisk) !== meta.sha256) fail("viewer/sim/gridfall_sim.wasm does not match gridfall_sim.json");
const srcSha = execSync("find src -type f \\( -name '*.cpp' -o -name '*.hpp' -o -name '*.h' \\) | LC_ALL=C sort | xargs sha256sum | sha256sum | cut -d' ' -f1",
  { cwd: ROOT, encoding: "utf8", shell: "/bin/bash" }).trim();
if (srcSha !== meta.source_sha256) {
  fail(`the wasm was built from other sources (meta ${meta.source_sha256.slice(0, 16)}, src/ now ${srcSha.slice(0, 16)}): run scripts/build_wasm.sh`);
} else ok(`provenance: ${meta.bytes} bytes, sha256 ${meta.sha256.slice(0, 16)}, built from the current src/ (${meta.compiler})`);
// the build recipe is part of provenance: changed flags with unchanged sources
// still mean a stale wasm (a zig version bump is caught by gate 20's rebuild)
const recipe = fs.readFileSync(path.join(ROOT, "scripts/build_wasm.sh"), "utf8").match(/^FLAGS="([^"]*)"/m);
if (!recipe || recipe[1] !== meta.flags) {
  fail(`meta.flags (${meta.flags}) differ from scripts/build_wasm.sh FLAGS (${recipe ? recipe[1] : "missing"}): run scripts/build_wasm.sh`);
} else ok("provenance: built with the flags scripts/build_wasm.sh sets today");

// ---- 2. the packed copy, under Node --------------------------------------
const html = fs.readFileSync(file, "utf8");
const m = html.match(/<script>window\.__GRIDFALL_SIM__ = (\{[\s\S]*?\});<\/script>/);
if (!m) { fail(`${path.relative(ROOT, file)} has no embedded simulation (pack_viewer.py SIM marker)`); process.exit(1); }
const sim = (0, eval)("(" + m[1] + ")");
if (sim.golden !== golden) fail(`the studio judges in-page runs against ${sim.golden || "nothing"}, not the golden ${golden}`);
const packedWasm = Buffer.from(sim.wasm, "base64");
if (sha(packedWasm) !== meta.sha256) fail("the studio embeds a different wasm than viewer/sim/gridfall_sim.wasm");
for (const [k, v] of Object.entries(sim.files)) {
  if (!fs.readFileSync(path.join(ROOT, k)).equals(Buffer.from(v, "base64"))) fail(`embedded ${k} differs from the content tree`);
}
// the host as packed (not the file on disk): what the page runs is what is tested
const GFWasi = new Function("module", sim.host + "\nreturn GFWasi;")({});
const files = {};
for (const [k, v] of Object.entries(sim.files)) files[k] = new Uint8Array(Buffer.from(v, "base64"));
const r = GFWasi.run(packedWasm, { args: ["--demo", "--trace", "build/trace_rainline.json", "--log", "build/demo.cmdlog"], files });
const nativeTrace = path.join(ROOT, "build/trace_rainline.json"), nativeLog = path.join(ROOT, "build/demo.cmdlog");
if (r.exitCode !== 0) fail(`wasm demo exited ${r.exitCode}: ${r.stderr.slice(0, 200)}`);
if (r.unsupported.length) fail(`the runtime called WASI functions the host does not implement: ${r.unsupported.join(", ")}`);
const misses = r.opened.filter((o) => !o.ok).map((o) => o.path);
if (r.stateHash !== golden) fail(`Node: state_hash ${r.stateHash}, golden ${golden}`);
else {
  const t = r.files.get("build/trace_rainline.json"), c = r.files.get("build/demo.cmdlog");
  const sameT = t && fs.existsSync(nativeTrace) && Buffer.from(t).equals(fs.readFileSync(nativeTrace));
  const sameC = c && fs.existsSync(nativeLog) && Buffer.from(c).equals(fs.readFileSync(nativeLog));
  if (!sameT) fail("Node: the wasm trace is not byte-identical to the native build/trace_rainline.json");
  if (!sameC) fail("Node: the wasm command log is not byte-identical to the native build/demo.cmdlog");
  if (sameT && sameC) {
    ok(`Node WASI host: demo state_hash=${r.stateHash} (golden) in ${Math.round(r.ms)} ms; trace (${t.length} B) and ` +
       `command log byte-identical to native${misses.length ? `; ${misses.length} optional file probe(s) answered ENOENT` : ""}`);
  }
}

// ---- 3. real Chromium ------------------------------------------------------
if (NODE_ONLY) {
  if (failures) { console.log(`FAIL wasm-sim: ${failures} problem(s)`); process.exit(1); }
  console.log("PASS wasm-sim (Node half): provenance, embedding and golden hash under the packed WASI host");
  process.exit(0);
}
(async () => {
  let chromium;
  try { ({ chromium } = require("playwright")); } catch (_) {
    if (failures) { console.log(`FAIL wasm-sim: ${failures} problem(s)`); process.exit(1); }
    console.log("SKIP wasm-sim: playwright is not installed (Node half passed; the in-browser run was NOT verified)");
    process.exit(2);
  }
  const browser = await chromium.launch({ args: ["--no-sandbox", "--disable-gpu-sandbox", "--use-gl=angle",
    "--use-angle=swiftshader", "--enable-unsafe-swiftshader"] });
  try {
    const page = await browser.newPage({ viewport: { width: 1280, height: 720 } });
    const errors = [];
    page.on("pageerror", (e) => errors.push(e.message));
    await page.goto("file://" + file, { waitUntil: "load" });
    await page.waitForFunction("window.__studioReady === true", { timeout: 60000 });
    const res = await page.evaluate(async () => {
      const st = window.__studio;
      st.bootGate.cut();
      st.setLiveMode(false);
      const before = st.wasmSim.state();
      const t0 = performance.now();
      const out = await st.wasmSim.run();
      const after = st.wasmSim.state();
      return { before: before.state, available: st.wasmSim.available(), out, wall: performance.now() - t0, after,
               ui: document.getElementById("wasmState").textContent };
    });
    if (!res.available) fail("Chromium: the studio reports no embedded simulation");
    else if (res.out.stateHash !== golden || !res.out.golden) fail(`Chromium: state_hash ${res.out.stateHash}, golden ${golden}`);
    else if (!res.out.worker) fail("Chromium: the simulation ran on the main thread, not in a Web Worker");
    else if (res.out.samples !== 350 || !res.after.loaded) fail(`Chromium: computed trace not loaded into the replay (${res.out.samples} samples)`);
    else ok(`Chromium: C++ sim ran in a Web Worker, state_hash=${res.out.stateHash} (golden), ${res.out.samples} samples ` +
            `swapped into the replay in ${Math.round(res.wall)} ms; panel shows "${res.ui}"`);
    if (errors.length) fail("page errors: " + errors.slice(0, 3).join(" | "));
  } finally {
    await browser.close();
  }
  if (failures) { console.log(`FAIL wasm-sim: ${failures} problem(s)`); process.exit(1); }
  console.log("PASS wasm-sim: the C++ simulation reproduces the golden hash under Node and in Chromium");
})().catch((e) => { console.log("FAIL wasm-sim: " + e.message); process.exit(1); });
