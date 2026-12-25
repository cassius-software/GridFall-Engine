#!/usr/bin/env python3
"""Independent validator for the placeholder GLBs/HDRs on disk.

Pure Python (no numpy), simulates the viewer's parseGlb and the skinning math
from viewer/shared/gridfall_render.js. Exits non-zero on any failure.
"""
import json
import os
import struct
import sys
import zlib
import math

ROOT = os.path.dirname(os.path.abspath(__file__)) + "/../.."

def read_glb(path):
    with open(path, "rb") as fh:
        data = fh.read()
    magic, ver, total = struct.unpack_from("<III", data, 0)
    assert magic == 0x46546C67, "bad magic"
    assert ver == 2, "bad version"
    assert total == len(data), f"size mismatch: {total} vs {len(data)}"
    off, j, binchunk = 12, None, b""
    while off < len(data):
        n, kind = struct.unpack_from("<II", data, off)
        chunk = data[off + 8:off + 8 + n]
        if kind == 0x4E4F534A:
            j = json.loads(chunk)
        elif kind == 0x004E4942:
            binchunk = chunk
        off += 8 + n
    assert j and binchunk, "missing JSON or BIN chunk"
    return j, binchunk


def accessor_array(j, b, i):
    a = j["accessors"][i]
    v = j["bufferViews"][a["bufferView"]]
    start = (v.get("byteOffset", 0) or 0) + (a.get("byteOffset", 0) or 0)
    ncomp = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a["type"]]
    comp = {5121: 1, 5122: 2, 5123: 2, 5125: 4, 5126: 4}[a["componentType"]]
    out = []
    for k in range(a["count"]):
        off = start + k * ncomp * comp
        vals = []
        for c in range(ncomp):
            o = off + c * comp
            if a["componentType"] == 5126:
                vals.append(struct.unpack_from("<f", b, o)[0])
            elif a["componentType"] == 5123:
                vals.append(struct.unpack_from("<H", b, o)[0])
            elif a["componentType"] == 5121:
                vals.append(b[o])
            elif a["componentType"] == 5124:
                vals.append(struct.unpack_from("<I", b, o)[0])
        out.append(vals)
    return out


def glb_check(path, expect_skin, want_name):
    j, b = read_glb(path)
    errors = []

    # accessors exist/in-range
    for i in range(len(j["accessors"])):
        acc = j["accessors"][i]
        v = j["bufferViews"][acc["bufferView"]]
        off = v.get("byteOffset", 0) or 0
        need = acc["count"] * {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[acc["type"]] * {5121: 1, 5122: 2, 5123: 2, 5125: 4, 5126: 4}[acc["componentType"]]
        if off + need > len(b):
            errors.append(f"accessor {i} out of range")

    # Meshes
    skins = j.get("skins", [])
    skin_joints = None
    if expect_skin:
        assert skins, "no skin"
        skin_joints = skins[0]["joints"]
    elif skins:
        errors.append("unexpected skin present")

    n_nodes = len(j.get("nodes", []))
    meshes = j.get("meshes", [])
    assert meshes, "no meshes"
    total_verts = 0
    total_tris = 0
    for mi, mesh in enumerate(meshes):
        for pi, prim in enumerate(mesh["primitives"]):
            att = prim["attributes"]
            for k in ("POSITION", "NORMAL", "TEXCOORD_0"):
                if k not in att:
                    errors.append(f"mesh {mi}/{pi} missing {k}")
            pos = accessor_array(j, b, att["POSITION"])
            nrm = accessor_array(j, b, att["NORMAL"])
            nv = len(pos)
            total_verts += nv
            for p in pos:
                if not all(math.isfinite(x) for x in p):
                    errors.append(f"mesh {mi}/{pi} non-finite POSITION")
            for i, p in enumerate(nrm):
                ln = math.sqrt(sum(x * x for x in p))
                if abs(ln - 1.0) > 0.02:
                    errors.append(f"mesh {mi}/{pi} normal {i} not unit ({ln})")
            if "indices" in prim:
                idx = accessor_array(j, b, prim["indices"])
                mx = max(i[0] for i in idx)
                if mx >= nv:
                    errors.append(f"mesh {mi}/{pi} index {mx} >= verts {nv}")
                total_tris += len(idx) // 3
            if "JOINTS_0" in att and "WEIGHTS_0" in att:
                jnt = accessor_array(j, b, att["JOINTS_0"])
                wgt = accessor_array(j, b, att["WEIGHTS_0"])
                for i, (jj, ww) in enumerate(zip(jnt, wgt)):
                    s = sum(ww)
                    if abs(s - 1.0) > 0.01:
                        errors.append(f"mesh {mi}/{pi} vert {i} weights sum {s}")
                    for v in jj:
                        if v >= len(skin_joints):
                            errors.append(f"mesh {mi}/{pi} joint {v} >= joint count {len(skin_joints)}")
            # verify joint node references exist
            if expect_skin:
                for jname in skin_joints:
                    if jname >= n_nodes:
                        errors.append(f"joint node index {jname} >= node count {n_nodes}")
    # skin
    if expect_skin:
        sk = skins[0]
        ibm = accessor_array(j, b, sk["inverseBindMatrices"])
        if len(ibm) != len(sk["joints"]):
            errors.append("IBM count != joints count")
        # world rest (chain) + IBM x rest = identity
        names = [j["nodes"][n].get("name", f"joint{n}") for n in sk["joints"]]
        parent = {}
        for ni, n in enumerate(j["nodes"]):
            for c in n.get("children", []):
                parent[c] = ni
        joint_index = {}
        for i, ni in enumerate(sk["joints"]):
            joint_index[ni] = i
        local = []
        for i, ni in enumerate(sk["joints"]):
            n = j["nodes"][ni]
            t = n.get("translation", [0, 0, 0])
            local.append((t[0], t[1], t[2]))
        # parent link between joints (walk past non-joint nodes)
        pidx = []
        for i, ni in enumerate(sk["joints"]):
            p = parent.get(ni)
            while p is not None and p not in joint_index:
                p = parent.get(p)
            pidx.append(joint_index.get(p, -1))
        rest = []
        for i in range(len(pidx)):
            if pidx[i] < 0:
                rest.append(list(local[i]))
            else:
                rest.append([rest[pidx[i]][0] + local[i][0],
                             rest[pidx[i]][1] + local[i][1],
                             rest[pidx[i]][2] + local[i][2]])
        worst = 0.0
        for i in range(len(rest)):
            t = rest[i]
            # IBM rows (column-major): col0 = [1,0,0,0], col3 = [-wx,-wy,-wz,1]
            ibm_col3 = ibm[i][12:16]  # col3 = m03,m13,m23,m33
            # verify IBM matches inverse of translation t:
            # col0 = [1,0,0,0], col1 = [0,1,0,0], col2 = [0,0,1,0], col3 = [-wx,-wy,-wz,1]
            e = [abs(ibm[i][0] - 1), abs(ibm[i][1]), abs(ibm[i][2]), abs(ibm[i][3]),
                 abs(ibm[i][4]), abs(ibm[i][5] - 1), abs(ibm[i][6]), abs(ibm[i][7]),
                 abs(ibm[i][8]), abs(ibm[i][9]), abs(ibm[i][10] - 1), abs(ibm[i][11]),
                 abs(ibm[i][12] - (-t[0])), abs(ibm[i][13] - (-t[1])), abs(ibm[i][14] - (-t[2])), abs(ibm[i][15] - 1)]
            worst = max(worst, max(e))
        if worst > 1e-4:
            errors.append(f"IBM x rest off identity by {worst}")
        # names match the poseSkeleton expectation (core joints)
        core_names = ["Pelvis", "Spine", "Spine1", "Spine2", "Head", "LUpperArm", "LForearm", "LHand",
                      "RUpperArm", "RForearm", "RHand", "LThigh", "LCalf", "LFoot",
                      "RThigh", "RCalf", "RFoot"]
        missing = [nm for nm in core_names if nm not in names]
        if missing:
            errors.append(f"missing core joints: {missing}")

    # images
    for im in j.get("images", []):
        v = j["bufferViews"][im["bufferView"]]
        data = b[v["byteOffset"]:v["byteOffset"] + v["byteLength"]]
        assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
        # check IHDR width/height
        assert data[12:16] == b"IHDR"
        iw, ih = struct.unpack_from(">II", data, 16)
        assert iw > 0 and ih > 0
        # decompress IDAT
        pos = 8
        idat = b""
        while pos < len(data):
            n = struct.unpack_from(">I", data, pos)[0]
            kind = data[pos + 4:pos + 8]
            if kind == b"IDAT":
                idat += data[pos + 8:pos + 8 + n]
            pos += 12 + n
        raw = zlib.decompress(idat)
        assert len(raw) >= ih * (1 + iw * 3), "bad IDAT length"

    assert total_tris > 0
    print(f"  {os.path.basename(path)}: {len(j['nodes'])} nodes, {len(meshes)} meshes, "
          f"{len(skins[0]['joints']) if skins else 0} bones, {total_verts} verts, {total_tris} tris")
    if errors:
        for e in errors:
            print(f"    ERROR: {e}")
        return False
    return True


def hdr_check(path):
    with open(path, "rb") as fh:
        data = fh.read()
    head = data[:200] if data.startswith(b"#?") else b""
    magic = head.split(b"\n", 1)[0]
    if not magic.startswith(b"#?RGBE") and not magic.startswith(b"#?RADIANCE"):
        print("  HDR: no Radiance header")
        return False
    rest = head.split(b"\n\n", 1)
    if len(rest) < 2:
        print("  HDR: header not terminated")
        return False
    dims = rest[1].split()
    if len(dims) < 4 or dims[0] != b"-Y" or dims[2] != b"+X":
        print(f"  HDR: bad dims line {dims}")
        return False
    h, w = int(dims[1]), int(dims[3])
    # decode RLE scanlines
    p = len(rest[0]) + 2 + len(rest[1] + b"\n")
    # simpler: skip to first byte of first scanline
    # find first non-newline byte after header
    # re-do: find the dims line end
    header_total = 0
    lines = data.split(b"\n")
    i = 0
    while i < len(lines) and lines[i] != b"":
        i += 1
    # header ends at line i (empty line); dims at i+1
    dims_line = lines[i + 1].split()
    h, w = int(dims_line[1]), int(dims_line[3])
    p = sum(len(l) + 1 for l in lines[:i + 2])
    for y in range(h):
        if w >= 8 and w < 32768 and data[p] == 2 and data[p + 1] == 2 and ((data[p + 2] << 8) | data[p + 3]) == w:
            p += 4
            scan = [[0] * 4 for _ in range(w)]
            for c in range(4):
                x = 0
                while x < w:
                    n = data[p]
                    p += 1
                    if n > 128:
                        n -= 128
                        v = data[p]
                        p += 1
                        for k in range(n):
                            scan[x][c] = v
                            x += 1
                    else:
                        for k in range(n):
                            scan[x][c] = data[p]
                            p += 1
                            x += 1
            for x in range(w):
                e = scan[x][3]
                if e == 0:
                    continue
                f = 2.0 ** (e - 136)
                if f <= 0:
                    print("  HDR: bad exponent")
                    return False
        else:
            print("  HDR: unexpected flat scanline (expected RLE)")
            return False
    print(f"  HDR rainline_night_1k.hdr: {w}x{h} RLE OK ({len(data)} bytes)")
    return True


if __name__ == "__main__":
    ok = True
    for rel, expect_skin in [
        ("characters/kira.glb", True),
        ("characters/grid_police.glb", True),
        ("characters/grid_atu.glb", True),
        ("props/lantern.glb", False),
    ]:
        path = os.path.join(ROOT, "content", "art", rel)
        if not os.path.exists(path):
            print(f"MISSING: {rel}")
            ok = False
            continue
        ok &= glb_check(path, expect_skin, rel)
    ok &= hdr_check(os.path.join(ROOT, "content", "art", "env", "rainline_night_1k.hdr"))
    print("VALIDATION:", "PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)
