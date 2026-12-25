#!/usr/bin/env node
// ===========================================================================
//  tools/ci/check_belief_js.js - gate 27: the browser's belief map is the
//  engine's, bit for bit
//
//  usage: node tools/ci/check_belief_js.js <kernel digest> <grid scenario hash> [packed studio]
//
//  Runs viewer/shared/gridfall_belief.js's mirrors of
//  tools/ci/belief_kernel_probe.cpp: the 256 000-hypothesis kernel probe and
//  the scripted 900-tick BeliefGrid scenario, and requires the digests the C++
//  builds printed. With a packed studio, also checks the module is embedded
//  and that the studio's copy is this file byte for byte.
// ===========================================================================
"use strict";
const fs = require("fs");
const path = require("path");
const ROOT = path.join(__dirname, "..", "..");
const SRC = path.join(ROOT, "viewer", "shared", "gridfall_belief.js");
const [wantDigest, wantGrid, studio] = process.argv.slice(2);
let fail = 0;
const ok = (m) => console.log("  ok   " + m);
const bad = (m) => { console.log("  FAIL " + m); fail++; };

require(SRC);
const B = globalThis.GFBelief;
const k = B.kernelProbe();
if (k.digest === wantDigest) ok(`JS kernel: ${k.hypotheses} hypotheses, ${k.locked} locked, digest=${k.digest} (the C++ digest)`);
else bad(`JS kernel digest ${k.digest}, the C++ builds print ${wantDigest}`);
const g = B.scenario();
if (g.hash === wantGrid) ok(`JS grid scenario: ${g.updates} revisions, ${g.locked} locked, ${g.suspect} suspect, hash=${g.hash} (the C++ hash)`);
else bad(`JS grid scenario hash ${g.hash}, the C++ builds print ${wantGrid}`);

// a few properties the studio's live guards rely on
const grid = new B.Grid().init(-20, 20, -20, 20);
grid.observe(4, 4, grid.tune.lr_sight, B.TIER.Empirical, 1);
grid.step(1);
const lead = grid.logOddsAt(4, 4);
grid.observe(4, 4, grid.tune.lr_report, B.TIER.Anecdotal, 1);
grid.step(1);
const s = grid.summary(4, 4);
if (lead > 2.0 && grid.logOddsAt(4, 4) > lead && s.top.length && s.top[0][3] === grid.cellOf(4, 4))
  ok(`an empirical sighting leads (${lead.toFixed(3)}); an agreeing anecdotal tip adds to it, never erases it`);
else bad(`belief properties: lead ${lead}, after tip ${grid.logOddsAt(4, 4)}, top ${JSON.stringify(s.top[0])}`);

if (studio) {
  const html = fs.readFileSync(studio, "utf8");
  const src = fs.readFileSync(SRC, "utf8").replace(/<\/script/g, "<\\/script");
  if (html.includes(src)) ok(`${path.basename(studio)} embeds gridfall_belief.js byte for byte`);
  else bad(`${path.basename(studio)} does not embed the current gridfall_belief.js (re-pack it)`);
}
if (!fail) console.log("PASS belief JS: kernel and grid match the engine bit for bit");
process.exit(fail ? 1 : 0);
