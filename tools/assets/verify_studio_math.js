#!/usr/bin/env node
// Skeleton/asset validation for the generated placeholder art, using the viewer's
// own parse/skeleton/skinning code (the same path check_studio.js exercises).
const fs = require("fs");
const path = require("path");
const render = require("../../viewer/shared/gridfall_render.js");

const ART = path.join(__dirname, "..", "..", "content", "art");
let failures = 0;
const fail = (m) => { console.error("FAIL " + m); failures++; };
const pass = (m) => console.log("  ok   " + m);

// 1. character skeletons
for (const name of ["kira", "grid_police", "grid_atu"]) {
  const buf = new Uint8Array(fs.readFileSync(path.join(ART, "characters", name + ".glb")));
  const data = render.parseGlb(buf);
  const skins = data.json.skins || [];
  if (skins.length !== 1) { fail(`${name}: expected 1 skin, got ${skins.length}`); continue; }
  const sk = render.buildSkeleton(data.json, data.accessor, 0);
  const names = sk.names;
  const joints = data.json.skins[0].joints;
  // joint node ids must be a permutation of skin joint list
  const uniqueNames = new Set(names);
  if (uniqueNames.size !== names.length) fail(`${name}: duplicated joint names`);
  // IBM x rest = identity
  let worst = 0;
  for (let j = 0; j < sk.n; j++) {
    const e = render.M.mul(sk.restGlobal[j], sk.ibm[j]);
    for (let k = 0; k < 16; k++) worst = Math.max(worst, Math.abs(e[k] - (k % 5 === 0 ? 1 : 0)));
  }
  if (sk.n < 80) fail(`${name}: ${sk.n} joints (< 80)`);
  if (worst > 1e-5) fail(`${name}: IBM x rest = I off by ${worst.toExponential(2)}`);
  // require core pose joints by name (same as viewer poseSkeleton)
  const needed = ["Pelvis", "Spine", "Spine1", "Spine2", "Head", "LUpperArm", "LForearm", "LHand",
                  "RUpperArm", "RForearm", "RHand", "LThigh", "LCalf", "LFoot",
                  "RThigh", "RCalf", "RFoot"];
  for (const nm of needed) if (sk.byName.get(nm) === undefined) fail(`${name}: missing core joint ${nm}`);
  // poses: walk/run/aim/dead/idle — finite matrices and every state moves the skeleton
  const rest = render.poseSkeleton(sk, { state: "idle", time: 0 }, { skin: new Float32Array(sk.n * 16) });
  let movedOk = true;
  for (const state of ["walk", "run", "aim", "dead"]) {
    const o = render.poseSkeleton(sk, { state, phase: 1.3, speed: state === "run" ? 6 : 2, time: 2.1, alert: state === "aim", aimPitch: 0.2 }, { skin: new Float32Array(sk.n * 16) });
    let d = 0, finite = true;
    for (let k = 0; k < o.skin.length; k++) {
      if (!Number.isFinite(o.skin[k])) finite = false;
      d = Math.max(d, Math.abs(o.skin[k] - rest.skin[k]));
    }
    if (!finite) { fail(`${name}: pose ${state} produced NaN/Infinity`); movedOk = false; }
    else if (d < 0.05) { fail(`${name}: pose ${state} does not move the skeleton (max delta ${d})`); movedOk = false; }
  }
  if (!failures) {}
  if (sk.n >= 80 && worst <= 1e-5 && movedOk) pass(`${name}: ${sk.n} joints, IBM x rest within ${worst.toExponential(1)}, poses finite and moving`);
}

// 2. lantern
{
  const buf = new Uint8Array(fs.readFileSync(path.join(ART, "props", "lantern.glb")));
  const data = render.parseGlb(buf);
  const mesh = data.json.meshes[0];
  const tris = mesh.primitives.reduce((a, p) => a + (data.json.accessors[p.indices].count / 3), 0);
  if (tris <= 0) fail("lantern: no triangles");
  else pass(`lantern: ${tris} triangles, ${mesh.primitives.length} prims, ${mesh.primitives.reduce((a, p) => a + data.json.accessors[p.attributes.POSITION].count, 0)} verts`);
}

// 3. HDR environment
{
  const buf = new Uint8Array(fs.readFileSync(path.join(ART, "env", "rainline_night_1k.hdr")));
  const hdr = render.decodeHdr(buf);
  if (!(hdr.w > 0 && hdr.h > 0)) fail("HDR: bad dims");
  const sh = render.shFromEquirect(hdr);
  if (!sh || sh.length !== 27 || !Array.from(sh).every(Number.isFinite)) fail("HDR: SH9 not 27 finite coeffs");
  else if (!(sh[0] > 0)) fail("HDR: SH[0] <= 0");
  else pass(`HDR: ${hdr.w}x${hdr.h} RGBE -> SH9 (${sh.length} coeffs, sh[0]=${sh[0].toFixed(4)})`);
}

console.log("VALIDATION:", failures ? "FAIL" : "PASS");
process.exit(failures ? 1 : 0);
