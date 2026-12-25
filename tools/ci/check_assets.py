#!/usr/bin/env python3
"""tools/ci/check_assets.py - WS-8 placeholder-art licence + integrity gate.

Runs inside gate 1 (content lint). It proves, from the files on disk:

  1. licences   every asset in tools/assets/manifest.json carries a licence on
                the permissive allow-list (CC0-1.0, MIT, CC-BY-4.0, CC-BY-3.0);
                copyleft, share-alike, non-commercial, no-derivatives and
                "editorial" terms are refused by name. Each asset's licence is
                backed by upstream evidence copied into docs/licenses/ and pinned
                by sha256 (the licence file itself, or the metadata whose SPDX id
                must equal the manifest's licence).
  2. lock       content/art/art.lock.json lists every file under content/art,
                each file matches its pinned sha256 and byte count, and each
                entry names a manifest asset with the same licence.
  3. credits    each asset has its own row in docs/THIRD_PARTY.md naming its
                file, source, licence and holder; the MIT notice is reproduced;
                the toolchain runtime linked into viewer/sim/gridfall_sim.wasm
                (wasi-libc, musl, cloudlibc, zig, LLVM) has its notices pinned in
                docs/licenses/ and named in THIRD_PARTY.md.
  4. GLB        every .glb parses as glTF 2.0; accessors stay inside their
                buffer views; indices stay inside the vertex range; normals are
                unit length; skin weights sum to 1 with joint indices in range;
                each inverse bind matrix inverts its joint's bind pose; images
                are real JPEG/PNG streams. (Needs numpy; without it this section
                fails by name and the others still run.)
  5. HDR        every .hdr has a Radiance header and a -Y H +X W size line.
  6. code       no copyleft or non-commercial licence grant in any file git
                tracks (GPL / LGPL / AGPL / MPL / EPL / CDDL / EUPL, CC BY-SA /
                NC / ND), matched on whitespace- and comment-normalised text so a
                header wrapped across comment lines is still found. The patterns
                prove themselves against canonical headers on every run.

Written for GRIDFALL. Copyright Julian Cassius Subban / JCS Technologies.
"""

from __future__ import annotations

import hashlib
import json
import os
import re
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "assets"))
try:
    import numpy as np
    from glb import accessor_array, read_glb, trs_to_mat  # noqa: E402
    NUMPY_ERROR = ""
except ImportError as e:  # sections 1-3, 5 and 6 still run
    np = None
    NUMPY_ERROR = str(e)

ALLOWED = {"CC0-1.0", "MIT", "CC-BY-4.0", "CC-BY-3.0"}
REFUSED_PATTERNS = [r"GPL", r"\bSA\b", r"ShareAlike", r"\bNC\b", r"NonCommercial", r"\bND\b", r"NoDerivatives",
                    r"[Ee]ditorial"]

failures = 0


def fail(msg):
    global failures
    failures += 1
    print(f"FAIL assets: {msg}")


def ok(msg):
    print(f"  ok   {msg}")


def load_json(rel):
    with open(os.path.join(ROOT, rel), "r", encoding="utf-8") as fh:
        return json.load(fh)


# ---------------------------------------------------------------- 1. licences
manifest = load_json("tools/assets/manifest.json")
allowed = set(manifest.get("allowed_licenses", []))
if allowed != ALLOWED:
    fail(f"manifest allow-list {sorted(allowed)} differs from the gate's {sorted(ALLOWED)}")
assets = {a["id"]: a for a in manifest["assets"]}
for aid, a in assets.items():
    lic = a.get("license", "")
    if lic not in ALLOWED:
        fail(f"{aid}: licence '{lic}' is not on the permissive allow-list")
    if any(re.search(p, lic) for p in REFUSED_PATTERNS):
        fail(f"{aid}: licence '{lic}' has copyleft / NC / ND terms")
    for key in ("source", "copyright", "license_url", "out", "license_evidence"):
        if not a.get(key):
            fail(f"{aid}: manifest entry has no '{key}'")


def sha_file(rel):
    with open(os.path.join(ROOT, rel), "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


# The phrase a licence statement for each allowed licence must contain, so the
# evidence constrains the licence id (a needle the manifest names is not enough).
LICENCE_PHRASE = {
    "MIT": r"Permission is hereby granted, free of charge",
    "CC0-1.0": r"CC0|publicdomain/zero|Creative Commons Zero",
    "CC-BY-4.0": r"creativecommons\.org/licenses/by/4\.0|Attribution 4\.0",
    "CC-BY-3.0": r"creativecommons\.org/licenses/by/3\.0|Attribution 3\.0",
}


def check_evidence(owner, ev, licence=None):
    """A pinned copy of the upstream licence statement backs the manifest's claim.
    kind "attribution" (a provenance credit that states no licence) is checked
    the same way but is not counted as a licence statement."""
    rel = ev.get("file", "")
    if not rel.startswith("docs/licenses/") or not os.path.exists(os.path.join(ROOT, rel)):
        fail(f"{owner}: licence evidence '{rel}' is missing (it must be a pinned copy under docs/licenses/)")
        return False
    if sha_file(rel) != ev.get("sha256"):
        fail(f"{owner}: {rel} does not match its pinned sha256")
        return False
    txt = open(os.path.join(ROOT, rel), "r", encoding="utf-8", errors="replace").read()
    for needle in ev.get("must_contain", []):
        if needle not in txt:
            fail(f"{owner}: {rel} does not contain '{needle}'")
            return False
    if ev.get("json_spdx"):
        ids = {e.get("spdx") for e in json.loads(txt).get("legal", [])}
        if not ids or ids != {licence}:
            fail(f"{owner}: {rel} declares {sorted(i for i in ids if i)}, the manifest says {licence}")
            return False
    if not ev.get("must_contain") and not ev.get("json_spdx"):
        fail(f"{owner}: licence evidence {rel} has nothing to check (must_contain or json_spdx)")
        return False
    if licence and ev.get("kind", "licence") == "licence" and not ev.get("json_spdx"):
        phrase = LICENCE_PHRASE.get(licence)
        if phrase and not re.search(phrase, txt):
            fail(f"{owner}: {rel} is filed as the licence statement but does not state {licence}")
            return False
    return True


n_before = failures
evidenced, attributed = 0, []
for aid, a in assets.items():
    ev = a.get("license_evidence")
    if not ev:
        fail(f"{aid}: no license_evidence (a pinned upstream statement under docs/licenses/)")
        continue
    if not check_evidence(aid, ev, a.get("license")):
        continue
    if ev.get("kind", "licence") == "licence":
        evidenced += 1
    else:
        # provenance only: the licence itself rests on a statement that could
        # not be copied into the tree; the manifest records where and when it was read
        ref = ev.get("licence_reference") or {}
        if not (ref.get("url") and re.fullmatch(r"[0-9a-f]{64}", ref.get("sha256", "")) and ref.get("states")):
            fail(f"{aid}: attribution-only evidence needs a licence_reference with url, sha256 and what it states")
        else:
            attributed.append(aid)
if failures == 0:
    ok(f"licences: {len(assets)} assets, all on the permissive allow-list "
       f"({', '.join(sorted({a['license'] for a in assets.values()}))}); {evidenced}/{len(assets)} backed by a pinned "
       f"upstream licence statement in docs/licenses/" +
       (f", {len(attributed)} by a pinned attribution plus a recorded licence page ({', '.join(attributed)})" if attributed else ""))

# -------------------------------------------------------------------- 2. lock
lock = load_json("content/art/art.lock.json")["outputs"]
art_dir = os.path.join(ROOT, "content", "art")
on_disk = set()
for dp, _dn, fns in os.walk(art_dir):
    for fn in fns:
        rel = os.path.relpath(os.path.join(dp, fn), ROOT).replace(os.sep, "/")
        if rel != "content/art/art.lock.json":
            on_disk.add(rel)
n_before = failures
for rel in sorted(on_disk - set(lock)):
    fail(f"{rel} is under content/art but not in art.lock.json (unpinned art)")
for rel, ent in sorted(lock.items()):
    path = os.path.join(ROOT, rel)
    if not os.path.exists(path):
        fail(f"{rel} is pinned in art.lock.json but missing")
        continue
    data = open(path, "rb").read()
    if hashlib.sha256(data).hexdigest() != ent["sha256"]:
        fail(f"{rel}: sha256 does not match art.lock.json")
    if len(data) != ent.get("bytes", len(data)):
        fail(f"{rel}: {len(data)} bytes, lock says {ent['bytes']}")
    a = assets.get(ent.get("asset"))
    if not a:
        fail(f"{rel}: lock names asset '{ent.get('asset')}' which the manifest does not list")
    elif a["license"] != ent.get("license"):
        fail(f"{rel}: lock licence {ent.get('license')} != manifest licence {a['license']}")
    elif a["out"] != rel:
        fail(f"{rel}: manifest says asset '{a['id']}' builds {a['out']}")
if failures == n_before:
    ok(f"lock: {len(lock)} files pinned by sha256, nothing unpinned under content/art")

# ----------------------------------------------------------------- 3. credits
tp_path = os.path.join(ROOT, "docs", "THIRD_PARTY.md")
tp = open(tp_path, "r", encoding="utf-8").read() if os.path.exists(tp_path) else ""
n_before = failures
if not tp:
    fail("docs/THIRD_PARTY.md is missing")
# one row per asset: | `path` | role | source | licence | holder |
rows = {}
for line in tp.splitlines():
    if line.startswith("| `"):
        cells = [c.strip() for c in line.strip().strip("|").split("|")]
        rows[cells[0].strip("`")] = cells
for aid, a in assets.items():
    r = rows.get(a["out"])
    if not r or len(r) < 5:
        fail(f"THIRD_PARTY.md has no row of its own for {a['out']} ({aid})")
        continue
    src_name = a["source"].split(" - ")[0].split(" via ")[0].strip()
    if src_name not in r[2]:
        fail(f"THIRD_PARTY.md row for {a['out']} does not name the source '{src_name}'")
    if r[3] != a["license"]:
        fail(f"THIRD_PARTY.md row for {a['out']} says licence '{r[3]}', the manifest says {a['license']}")
    holder = a["copyright"].split(";")[0].strip()
    if holder not in r[4]:
        fail(f"THIRD_PARTY.md row for {a['out']} does not credit '{holder}'")
    if a["license"].startswith("CC-BY") and a["license_url"] not in tp:
        fail(f"{aid}: CC-BY needs the licence URL {a['license_url']} in THIRD_PARTY.md")
    ev = a.get("license_evidence", {}).get("file", "")
    if ev and ev not in tp:
        fail(f"THIRD_PARTY.md does not point at the licence evidence {ev} for {aid}")
if any(a["license"] == "MIT" for a in assets.values()):
    if "Permission is hereby granted, free of charge" not in tp:
        fail("MIT assets are shipped but THIRD_PARTY.md does not carry the MIT permission notice")
# third-party code inside the browser build of the simulation: the toolchain
# runtime the static link pulls in, and the published PCG32 generator. The set
# is fixed here, not read from the manifest, so dropping a manifest entry fails.
REQUIRED_RUNTIME_NOTICES = {
    "docs/licenses/wasi-libc-LICENSE.txt", "docs/licenses/wasi-libc-LICENSE-MIT.txt",
    "docs/licenses/musl-COPYRIGHT.txt", "docs/licenses/cloudlibc-LICENSE.txt", "docs/licenses/zig-LICENSE.txt",
    "docs/licenses/llvm-libcxx-LICENSE.txt", "docs/licenses/llvm-libcxxabi-LICENSE.txt",
    "docs/licenses/pcg-c-basic-LICENSE.txt",
}
WASM = "viewer/sim/gridfall_sim.wasm"
rt = manifest.get("runtime_notices", {})
rt_ok = 0
if os.path.exists(os.path.join(ROOT, WASM)):                 # the shipped file decides, not the manifest
    if rt.get("applies_to") != WASM:
        fail(f"runtime_notices.applies_to must be {WASM} (it is {rt.get('applies_to')!r})")
    if not rt.get("files"):
        fail("viewer/sim/gridfall_sim.wasm is shipped but the manifest lists no runtime_notices")
    listed = {f.get("file") for f in rt.get("files", [])}
    if listed != REQUIRED_RUNTIME_NOTICES:
        fail(f"runtime_notices must list exactly the required notices: missing {sorted(REQUIRED_RUNTIME_NOTICES - listed)}, "
             f"unexpected {sorted(listed - REQUIRED_RUNTIME_NOTICES)}")
    for f in rt.get("files", []):
        if check_evidence("runtime notice", f):
            rt_ok += 1
        if f["file"] not in tp:
            fail(f"THIRD_PARTY.md does not point at the runtime notice {f['file']}")
    for needle in ("wasi-libc", "musl", "cloudlibc", "Nuxi", "Zig contributors", "LLVM-exception", "Melissa O'Neill"):
        if needle not in tp:
            fail(f"THIRD_PARTY.md does not credit '{needle}' for third-party code in the wasm")
    if rt_ok != len(REQUIRED_RUNTIME_NOTICES):
        fail(f"{rt_ok} of {len(REQUIRED_RUNTIME_NOTICES)} required runtime notices are pinned and present")
if failures == n_before:
    ok(f"credits: one THIRD_PARTY.md row per asset with its source, licence and holder, the MIT notice, "
       f"and {rt_ok} pinned notices for third-party code in the wasm (wasi-libc, musl, cloudlibc, zig, LLVM, PCG32)")


# --------------------------------------------------------------------- 4. GLB
def node_local(n):
    if "matrix" in n:
        return np.array(n["matrix"], dtype=np.float64).reshape(4, 4).T
    return trs_to_mat(n.get("translation", [0, 0, 0]), n.get("rotation", [0, 0, 0, 1]), n.get("scale", [1, 1, 1]))


def tangent_convention(pos, nrm, tan, uv, idx):
    """Fraction of triangle corners whose glTF bitangent cross(N, T) * w points
    up the image. glTF UVs run v down the image and its normal maps store +Y as
    image up, so the bitangent must oppose dP/dv. Corners of triangles with
    degenerate UVs are not counted."""
    pos, nrm, tan, uv = (np.asarray(x, dtype=np.float64) for x in (pos, nrm, tan, uv))
    tri = np.asarray(idx, dtype=np.int64).reshape(-1, 3)
    e1, e2 = pos[tri[:, 1]] - pos[tri[:, 0]], pos[tri[:, 2]] - pos[tri[:, 0]]
    a1, a2 = uv[tri[:, 1]] - uv[tri[:, 0]], uv[tri[:, 2]] - uv[tri[:, 0]]
    det = a1[:, 0] * a2[:, 1] - a2[:, 0] * a1[:, 1]
    ok = np.abs(det) > 1e-12
    if not ok.any():
        return 1.0
    dpdv = (a1[ok, 0:1] * e2[ok] - a2[ok, 0:1] * e1[ok]) / det[ok, None]      # Cramer's rule for dP/dv
    up = 0
    for c in range(3):
        k = tri[ok, c]
        bit = np.cross(nrm[k], tan[k, :3]) * tan[k, 3:4]
        up += int(np.sum(np.einsum("ij,ij->i", bit, dpdv) < 0.0))
    return up / (3 * int(ok.sum()))


def check_glb(rel):
    data = open(os.path.join(ROOT, rel), "rb").read()
    try:
        j, b = read_glb(data)
    except Exception as e:  # noqa: BLE001
        fail(f"{rel}: not a valid glTF 2.0 binary ({e})")
        return None
    report = {"tris": 0, "verts": 0, "joints": 0, "images": 0}
    for ai in range(len(j.get("accessors", []))):
        try:
            accessor_array(j, b, ai)
        except Exception as e:  # noqa: BLE001
            fail(f"{rel}: accessor {ai}: {e}")
            return None
    for mi, mesh in enumerate(j.get("meshes", [])):
        for pi, prim in enumerate(mesh["primitives"]):
            pos = accessor_array(j, b, prim["attributes"]["POSITION"])
            nv = len(pos)
            report["verts"] += nv
            if not np.all(np.isfinite(pos)):
                fail(f"{rel}: mesh {mi}/{pi} has non-finite positions")
            if "indices" in prim:
                idx = accessor_array(j, b, prim["indices"])
                if idx.size and int(idx.max()) >= nv:
                    fail(f"{rel}: mesh {mi}/{pi} index {int(idx.max())} >= vertex count {nv}")
                report["tris"] += idx.size // 3
            if "NORMAL" in prim["attributes"]:
                nrm = accessor_array(j, b, prim["attributes"]["NORMAL"]).astype(np.float64)
                ln = np.linalg.norm(nrm, axis=1)
                if ln.size and np.abs(ln - 1).max() > 0.02:
                    fail(f"{rel}: mesh {mi}/{pi} normals are not unit length (worst {ln.min():.3f}..{ln.max():.3f})")
            att = prim["attributes"]
            if "TANGENT" in att and "NORMAL" in att and "TEXCOORD_0" in att and "indices" in prim:
                agree = tangent_convention(pos, accessor_array(j, b, att["NORMAL"]), accessor_array(j, b, att["TANGENT"]),
                                           accessor_array(j, b, att["TEXCOORD_0"]), accessor_array(j, b, prim["indices"]))
                report["tangent_up"] = min(report.get("tangent_up", 1.0), agree)
                if agree < 0.9:
                    fail(f"{rel}: mesh {mi}/{pi} tangent handedness is flipped: cross(N, T) * w points up the image "
                         f"(towards decreasing v, as glTF requires) at only {agree:.1%} of corners")
            if "WEIGHTS_0" in prim["attributes"]:
                w = accessor_array(j, b, prim["attributes"]["WEIGHTS_0"]).astype(np.float64)
                if w.dtype != np.float64:
                    w = w.astype(np.float64)
                s = w.sum(axis=1)
                if np.abs(s - 1).max() > 0.01:
                    fail(f"{rel}: mesh {mi}/{pi} skin weights do not sum to 1 (worst {np.abs(s - 1).max():.4f})")
                jt = accessor_array(j, b, prim["attributes"]["JOINTS_0"])
                skins = j.get("skins", [])
                nj = max((len(sk["joints"]) for sk in skins), default=0)
                if jt.size and int(jt.max()) >= nj:
                    fail(f"{rel}: mesh {mi}/{pi} joint index {int(jt.max())} >= joint count {nj}")
    # skins: IBM x bind global == identity
    parent = {}
    for i, n in enumerate(j.get("nodes", [])):
        for c in n.get("children", []):
            parent[c] = i
    glob = {}

    def g(i):
        if i not in glob:
            m = node_local(j["nodes"][i])
            glob[i] = g(parent[i]) @ m if i in parent else m
        return glob[i]

    for si, sk in enumerate(j.get("skins", [])):
        ibm = accessor_array(j, b, sk["inverseBindMatrices"]).astype(np.float64)
        if len(ibm) != len(sk["joints"]):
            fail(f"{rel}: skin {si} has {len(ibm)} inverse bind matrices for {len(sk['joints'])} joints")
            continue
        worst = 0.0
        for k, jn in enumerate(sk["joints"]):
            inv = ibm[k].reshape(4, 4).T
            if abs(np.linalg.det(inv[:3, :3])) < 1e-9:
                fail(f"{rel}: skin {si} joint {k} inverse bind matrix is singular")
                continue
            worst = max(worst, float(np.abs(g(jn) @ inv - np.eye(4)).max()))
        if worst > 1e-3:
            fail(f"{rel}: skin {si} inverse bind matrices do not invert the bind pose (max error {worst:.2e})")
        report["joints"] = max(report["joints"], len(sk["joints"]))
    for ii, im in enumerate(j.get("images", [])):
        v = j["bufferViews"][im["bufferView"]]
        head = b[v.get("byteOffset", 0):v.get("byteOffset", 0) + 8]
        mime = im.get("mimeType", "")
        if mime == "image/jpeg" and head[:3] != b"\xff\xd8\xff":
            fail(f"{rel}: image {ii} claims JPEG but is not a JPEG stream")
        elif mime == "image/png" and head != b"\x89PNG\r\n\x1a\n":
            fail(f"{rel}: image {ii} claims PNG but is not a PNG stream")
        elif mime not in ("image/jpeg", "image/png"):
            fail(f"{rel}: image {ii} has unsupported type '{mime}'")
        report["images"] += 1
    return report


def check_hdr(rel):
    data = open(os.path.join(ROOT, rel), "rb").read(4096)
    if not (data.startswith(b"#?RADIANCE") or data.startswith(b"#?RGBE")):
        fail(f"{rel}: no Radiance header")
        return None
    head, sep, rest = data.partition(b"\n\n")
    if not sep:
        fail(f"{rel}: Radiance header is not terminated")
        return None
    m = re.match(rb"-Y (\d+) \+X (\d+)\n", rest)
    if not m:
        fail(f"{rel}: unsupported or missing size line")
        return None
    if b"FORMAT=32-bit_rle_rgbe" not in head:
        fail(f"{rel}: not 32-bit RLE RGBE")
    return {"w": int(m.group(2)), "h": int(m.group(1))}


n_before = failures
summary = []
if np is None:
    fail(f"GLB integrity needs numpy ({NUMPY_ERROR}); install python3-numpy")
for rel in sorted(lock):
    if rel.endswith(".glb") and np is not None:
        r = check_glb(rel)
        if r:
            summary.append(f"{os.path.basename(rel)} {r['tris']} tris" + (f"/{r['joints']} joints" if r["joints"] else "")
                           + (f", bitangent up the image at {r['tangent_up']:.1%} of corners" if "tangent_up" in r else ""))
    elif rel.endswith(".hdr"):
        r = check_hdr(rel)
        if r:
            summary.append(f"{os.path.basename(rel)} {r['w']}x{r['h']}")
if failures == n_before:
    ok("GLB/HDR integrity: " + ", ".join(summary))

# -------------------------------------------------------------------- 6. code
# Licence *grants*, not mentions: "GPLv2" in prose or the LLVM exception's
# reference to GPLv2 is not a grant; a GNU/Mozilla/Eclipse licence name, the
# FSF "is free software; you can redistribute it" sentence, a copyleft or
# non-commercial SPDX id, or a CC BY-SA / NC / ND name is.
# An SPDX expression is licence ids joined by AND / OR / WITH; the match may
# not run past the expression into whatever text follows it.
GRANTS = (
    r"GNU (LESSER |LIBRARY |AFFERO )?GENERAL PUBLIC LICEN[CS]E"
    r"|IS FREE SOFTWARE[;:,]? YOU CAN REDISTRIBUTE IT"
    r"|MOZILLA PUBLIC LICEN[CS]E|ECLIPSE PUBLIC LICEN[CS]E|COMMON DEVELOPMENT AND DISTRIBUTION LICEN[CS]E"
    r"|EUROPEAN UNION PUBLIC LICEN[CS]E"
    r"|SPDX-LICENSE-IDENTIFIER: ?(?:\( ?)*(?:[A-Z0-9.+-]+ ?(?:\) ?)*(?:AND|OR|WITH) (?:\( ?)*)*"
    r"(A?GPL|LGPL|MPL|EPL|CDDL|EUPL|CC-BY-(?:NC|SA|ND))")
# Creative Commons names: a grant in code or art, a word in the policy files
CC_NAMES = (
    r"|CREATIVE COMMONS ATTRIBUTION[- ](NON-?COMMERCIAL|SHARE-?ALIKE|NO-?DERIVATIVES?)"
    r"|\bCC[- ]BY[- ](NC|SA|ND)\b")
COPYLEFT = re.compile(GRANTS + CC_NAMES)
COPYLEFT_GRANTS_ONLY = re.compile(GRANTS)


def normalise(txt):
    """Comment markers (left and right borders) and line breaks removed,
    whitespace collapsed, upper case."""
    txt = txt.replace("\r\n", "\n").replace("\r", "\n")                     # CRLF / CR files
    txt = re.sub(r"(?m)[ \t]+(?:\*+/|\*+|#+|-->|\|)[ \t]*$", " ", txt)        # box-comment right border
    txt = re.sub(r"(?m)^[ \t]*(?://+!?|/\*+!?|\*+/?|#+!?|;+|--+|<!--|-->|REM\b|dnl\b)", " ", txt)
    return re.sub(r"\s+", " ", txt).upper()


# the patterns must catch the canonical headers, every run
FIXTURES = {
    "GPL-2.0": " * This program is free software; you can redistribute it and/or modify\n * it under the terms of the GNU General Public License as published by",
    "GPL-3.0 wrapped": "# under the terms of the GNU General\n# Public License as published by the Free Software Foundation",
    "LGPL-2.1": " * This library is free software; you can redistribute it and/or\n * modify it under the terms of the GNU Lesser General Public\n * License as published by the Free Software Foundation",
    "LGPL-2.0": "// You should have received a copy of the GNU Library General Public\n// License along with this library",
    "AGPL-3.0": "GNU AFFERO GENERAL PUBLIC LICENSE\n   Version 3, 19 November 2007",
    "GPL title": "                    GNU GENERAL PUBLIC LICENSE\n                       Version 2, June 1991",
    "SPDX GPL": "// SPDX-License-Identifier: GPL-2.0-or-later",
    "SPDX dual": "/* SPDX-License-Identifier: (MIT OR LGPL-2.1-only) */",
    "SPDX MPL": "# SPDX-License-Identifier: MPL-2.0",
    "MPL text": "This Source Code Form is subject to the terms of the Mozilla Public\n * License, v. 2.0.",
    "Shadertoy default": "// License Creative Commons Attribution-NonCommercial-ShareAlike 3.0 Unported License.",
    "CC BY-SA": "Licensed CC BY-SA 4.0",
    "SPDX nested (kernel UAPI)": "/* SPDX-License-Identifier: ((GPL-2.0 WITH Linux-syscall-note) OR BSD-3-Clause) */",
    "SPDX operator then nesting": "// SPDX-License-Identifier: MIT AND ((Apache-2.0 OR LGPL-2.1-only))",
    "box-wrapped GPL": "/* it under the terms of the GNU General   */\n/* Public License as published by the Free */",
    "box-wrapped FSF": "# This program is free software; you can   #\n# redistribute it and/or modify it        #",
    "box-wrapped GPL, CRLF": "/* it under the terms of the GNU General   */\r\n/* Public License as published by the Free */\r\n",
    "box-wrapped FSF, CRLF": "# This program is free software; you can   #\r\n# redistribute it and/or modify it        #\r\n",
}
NOT_GRANTS = {
    "prose": "vkQuake3 / ioq3 are GPLv2; nothing here is derived from them.",
    "LLVM exception": "software that is licensed under the GPLv2 (\"Combined Software\") and if a",
    "MIT": "Permission is hereby granted, free of charge, to any person obtaining a copy",
    "BSD": "Redistribution and use in source and binary forms, with or without modification",
    "SPDX then prose": "// SPDX-License-Identifier: BSL-1.0\n//  Catch v3.5.4\n//  unlike LGPL code, this header",
    "SPDX LLVM": "// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception",
    "SPDX nested permissive": "/* SPDX-License-Identifier: ((MIT OR Apache-2.0) AND BSD-3-Clause) */",
}
missed = [k for k, v in FIXTURES.items() if not COPYLEFT.search(normalise(v))]
false_hits = [k for k, v in NOT_GRANTS.items() if COPYLEFT.search(normalise(v))]
if missed:
    fail(f"copyleft patterns miss canonical headers: {', '.join(missed)}")
if false_hits:
    fail(f"copyleft patterns flag permissive text: {', '.join(false_hits)}")

# This gate's own source holds the canonical copyleft headers as fixtures.
SELF = "tools/ci/check_assets.py"
# Files that *document* the licence policy list the refused Creative Commons
# licences by name (a "share-alike is refused" sentence spelled with the short
# CC name), so they are scanned for licence grants only. That is not a hole: every asset's licence is checked against
# the allow-list row by row above, and these files still fail on any GNU /
# Mozilla / Eclipse grant, the FSF sentence or a copyleft SPDX id.
POLICY_TEXT = {
    "docs/THIRD_PARTY.md": "names the refused licences",
    "tools/assets/manifest.json": "refused_licenses_examples",
    "STATUS.md": "describes what the scan refuses",
}
SKIP_DIRS = {".git", ".cache", "build", "build_native", "build_release", "_chat_upload", "_fix_backups", "node_modules"}


def tracked_files():
    try:
        # tracked files plus new files not yet committed (but not ignored ones)
        out = subprocess.run(["git", "-C", ROOT, "ls-files", "-z", "--cached", "--others", "--exclude-standard"],
                             capture_output=True, check=True)
        files = [f for f in out.stdout.decode("utf-8", "replace").split("\0") if f]
        if files:
            return sorted(set(files)), "git ls-files, tracked and new"
    except (OSError, subprocess.CalledProcessError):
        pass
    files = []
    for dp, dn, fns in os.walk(ROOT):
        dn[:] = [d for d in dn if d not in SKIP_DIRS]
        files += [os.path.relpath(os.path.join(dp, fn), ROOT).replace(os.sep, "/") for fn in fns]
    return files, "a walk of the tree"


n_before = failures
scanned = 0
files, how = tracked_files()
policy_seen = 0
for rel in files:
    if rel == SELF:
        continue
    path = os.path.join(ROOT, rel)
    try:
        with open(path, "rb") as fh:
            raw = fh.read()
    except OSError:
        continue
    if b"\0" in raw[:8192]:
        continue                                  # binary (art, wasm, images)
    scanned += 1
    if rel in POLICY_TEXT:
        policy_seen += 1
    m = (COPYLEFT_GRANTS_ONLY if rel in POLICY_TEXT else COPYLEFT).search(normalise(raw.decode("utf-8", "replace")))
    if m:
        fail(f"{rel}: carries a copyleft / non-commercial licence grant ('{m.group(0)[:60]}')")
if failures == n_before:
    ok(f"clean-room: no copyleft or non-commercial licence grant in {scanned} text files ({how}); "
       f"patterns proven on {len(FIXTURES)} canonical headers and {len(NOT_GRANTS)} permissive texts; "
       f"{policy_seen} policy file(s) checked for grants only")

if failures:
    print(f"FAIL assets: {failures} problem(s)")
    sys.exit(1)
print("PASS assets: licences with pinned evidence, sha256 lock, per-asset credits + runtime notices, GLB/HDR integrity, no copyleft code")
