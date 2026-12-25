#!/usr/bin/env python3
"""GRIDFALL placeholder-art pipeline (WS-8).

  python3 tools/assets/build_assets.py            fetch (cached, sha-256 pinned) + convert
  python3 tools/assets/build_assets.py --pin      record the sha-256 of every source file
  python3 tools/assets/build_assets.py --check    verify content/art against the lock file only

Every third-party file is listed in tools/assets/manifest.json with its source
URL, licence (SPDX) and sha-256. A licence outside the manifest's allow-list
(copyleft, non-commercial, no-derivatives) stops the build. Converted outputs go
to content/art/ and are recorded in content/art/art.lock.json (output sha-256 ->
the manifest entry it came from), which tools/ci/check_assets.py verifies.

Characters (binary FBX + TGA) are converted by our own FBX reader and glTF
writer: centimetres -> metres, Y up, bind pose = rest pose, four weights per
vertex, tangents generated, real-world insignia painted out of the textures
(manifest "paint_out"), textures resized to JPEG, and the specular map turned
into a metallic-roughness map (roughness from specular, metal 0).

Copyright Julian Cassius Subban / JCS Technologies.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
import sys
import urllib.request

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, HERE)

import fbx_reader as F  # noqa: E402
import glb as G  # noqa: E402

MANIFEST = os.path.join(HERE, "manifest.json")
CACHE = os.path.join(ROOT, ".cache", "assets")
ART = os.path.join(ROOT, "content", "art")
LOCK = os.path.join(ART, "art.lock.json")
GENERATOR = "GRIDFALL tools/assets/build_assets.py (clean-room FBX reader + glTF writer)"


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def fetch(url: str, dest: str, want: str | None) -> bytes:
    if os.path.exists(dest):
        data = open(dest, "rb").read()
        if want is None or sha256(data) == want:
            return data
    os.makedirs(os.path.dirname(dest), exist_ok=True)
    with urllib.request.urlopen(url, timeout=120) as r:
        data = r.read()
    if want is not None and sha256(data) != want:
        raise SystemExit(f"sha-256 mismatch for {url}: got {sha256(data)}, manifest pins {want}")
    with open(dest + ".part", "wb") as f:
        f.write(data)
    os.replace(dest + ".part", dest)
    return data


def source_files(asset, pin):
    """Downloads every file of a manifest entry; returns {relative path: bytes}."""
    out = {}
    for rel, want in asset["files"].items():
        dest = os.path.join(CACHE, asset["id"], rel)
        data = fetch(asset["base"] + rel, dest, None if pin else want)
        if pin:
            asset["files"][rel] = sha256(data)
        out[rel] = data
    return out


# ---------------------------------------------------------------------------
#  textures
# ---------------------------------------------------------------------------

def _img(data):
    from PIL import Image
    im = Image.open(io.BytesIO(data))
    im.load()
    return im


def jpeg(im, size, quality):
    from PIL import Image
    if im.mode not in ("RGB", "L"):
        im = im.convert("RGB")
    if size and max(im.size) > size:
        im = im.resize((size, size), Image.LANCZOS)
    b = io.BytesIO()
    im.save(b, "JPEG", quality=quality, optimize=True, progressive=False, subsampling=0 if quality >= 90 else 2)
    return b.getvalue()


def paint_out(asset, filename, im):
    """Removes real-world marks (national flags, unit insignia, tabs, rank, police
    emblems) that the source textures carry. The licence covers the author's
    copyright, not third-party marks, and a placeholder enemy must not wear a real
    country's or unit's insignia. Rectangles are in source-texture pixels.

      "fill":  the rectangle takes the median colour of a 3-px ring around it
               (a blank velcro patch, which is what a de-badged uniform shows);
      "clone": the rectangle is replaced by the fabric at an offset (dx, dy),
               feathered over `feather` px so no seam shows.
    Each op lists the texture files it applies to, so a patch outline can also
    be removed from the normal and specular maps."""
    ops = [op for op in asset.get("paint_out", []) if filename.lower() in (f.lower() for f in op["files"])]
    if not ops:
        return im
    from PIL import Image, ImageDraw, ImageFilter
    mode = im.mode
    im = im.convert("RGB")
    a = np.asarray(im).copy()
    h, w = a.shape[:2]
    for op in ops:
        x0, y0, x1, y1 = op["rect"]
        if not (0 <= x0 < x1 <= w and 0 <= y0 < y1 <= h):
            raise SystemExit(f"{asset['id']}: paint_out rect {op['rect']} is outside {filename} ({w}x{h})")
        f = int(op.get("feather", 3))
        if op["mode"] == "fill":
            r0, r1 = max(0, y0 - 3), min(h, y1 + 3)
            c0, c1 = max(0, x0 - 3), min(w, x1 + 3)
            ring = np.concatenate([a[r0:y0, c0:c1].reshape(-1, 3), a[y1:r1, c0:c1].reshape(-1, 3),
                                   a[y0:y1, c0:x0].reshape(-1, 3), a[y0:y1, x1:c1].reshape(-1, 3)])
            src = np.empty_like(a)
            src[...] = np.median(ring, axis=0).astype(np.uint8)
        elif op["mode"] == "clone":
            dx, dy = op["from"]
            src = np.roll(a, shift=(-dy, -dx), axis=(0, 1))
            if not (0 <= x0 - f + dx and x1 + f + dx <= w and 0 <= y0 - f + dy and y1 + f + dy <= h):
                raise SystemExit(f"{asset['id']}: paint_out clone source for {op['rect']} leaves {filename}")
        else:
            raise SystemExit(f"{asset['id']}: unknown paint_out mode {op['mode']}")
        mask = Image.new("L", (w, h), 0)
        ImageDraw.Draw(mask).rectangle([x0 - f, y0 - f, x1 + f - 1, y1 + f - 1], fill=255)
        if f > 0:
            mask = mask.filter(ImageFilter.BoxBlur(f))
            # the rectangle itself is always fully covered
            ImageDraw.Draw(mask).rectangle([x0, y0, x1 - 1, y1 - 1], fill=255)
        k = np.asarray(mask, dtype=np.float32)[..., None] / 255.0
        a = np.round(a * (1.0 - k) + src * k).astype(np.uint8)
    out = Image.fromarray(a, "RGB")
    return out if mode == "RGB" else out.convert(mode) if mode in ("L", "RGBA") else out


def spec_to_metal_rough(im, size):
    """Rocketbox specular (grey) -> glTF metallicRoughness (G roughness, B metal 0)."""
    from PIL import Image
    a = np.asarray(im.convert("L").resize((size, size), Image.LANCZOS), dtype=np.float32) / 255.0
    rough = np.clip(0.96 - 0.78 * np.power(a, 0.6), 0.22, 0.96)
    rgb = np.zeros((size, size, 3), dtype=np.uint8)
    rgb[..., 0] = 255
    rgb[..., 1] = np.round(rough * 255).astype(np.uint8)
    rgb[..., 2] = 0
    return jpeg(Image.fromarray(rgb, "RGB"), None, 90)


# ---------------------------------------------------------------------------
#  characters: FBX -> GLB
# ---------------------------------------------------------------------------

CM = np.diag([0.01, 0.01, 0.01, 1.0])
CM_INV = np.diag([100.0, 100.0, 100.0, 1.0])


def to_m(m):
    return CM @ np.asarray(m, dtype=np.float64) @ CM_INV


def tangents(pos, nrm, uv, idx):
    """glTF TANGENT (xyz + handedness w) per vertex.

    Each triangle's edges are a linear map of its UV edges: edge_k = du_k * U +
    dv_k * V, where U and V are the surface directions of increasing u and v.
    The 2 x 2 system is solved for U per triangle (triangles whose UVs are
    degenerate contribute nothing), U is summed at the corners, made
    perpendicular to the vertex normal and normalised.

    The handedness w follows glTF: the UVs passed in are already glTF UVs (v
    runs down the image) and glTF normal maps store +Y as image up, so the
    bitangent cross(N, T) * w must point towards decreasing v. Since
    edge_1 x edge_2 = det(duv) (U x V), where the face normal agrees with the
    vertex normal N x U runs along +V for det > 0, so w = -1 there and +1 where
    det < 0. The vote is weighted by face area and its agreement with the vertex
    normal. tools/ci/check_assets.py checks the result on every converted mesh.
    """
    corners = idx.T                                     # (3, n): corner k of every triangle
    edges = np.stack([pos[corners[1]] - pos[corners[0]], pos[corners[2]] - pos[corners[0]]], axis=1)   # (n, 2, 3)
    duv = np.stack([uv[corners[1]] - uv[corners[0]], uv[corners[2]] - uv[corners[0]]], axis=1)          # (n, 2, 2)
    winding = np.linalg.det(duv)
    usable = np.abs(winding) > 1e-12
    system = np.where(usable[:, None, None], duv, np.eye(2))
    rhs = np.where(usable[:, None, None], edges, 0.0)
    uv_dirs = np.linalg.solve(system, rhs)             # (n, 2, 3): rows U and V
    face = np.cross(edges[:, 0], edges[:, 1])          # length = 2 x area
    acc_u = np.zeros_like(pos)
    acc_hand = np.zeros(len(pos))
    for c in corners:
        np.add.at(acc_u, c, uv_dirs[:, 0])
        np.add.at(acc_hand, c, np.sign(winding) * usable * np.einsum("ij,ij->i", face, nrm[c]))
    acc_u -= nrm * np.einsum("ij,ij->i", nrm, acc_u)[:, None]
    length = np.linalg.norm(acc_u, axis=1)
    side = np.cross(nrm, np.array([0.0, 1.0, 0.0]))    # any perpendicular, for vertices with no usable UVs
    side[np.linalg.norm(side, axis=1) < 1e-6] = [1.0, 0.0, 0.0]
    side /= np.linalg.norm(side, axis=1)[:, None]
    tan = np.where((length > 1e-9)[:, None], acc_u / np.maximum(length, 1e-12)[:, None], side)
    hand = np.where(acc_hand > 0.0, -1.0, 1.0)
    return np.hstack([tan, hand[:, None]]).astype(np.float32)


def convert_character(asset, files, report):
    fbx_rel = next(k for k in files if k.lower().endswith(".fbx"))
    sc = F.load(files[fbx_rel])
    meshes = F.meshes(sc)
    skins = {s.mesh_model: s for s in F.skins(sc)}
    if len(meshes) != 1 or meshes[0].model_id not in skins:
        raise SystemExit(f"{asset['id']}: expected one skinned mesh, found {len(meshes)}")
    m, skin = meshes[0], skins[meshes[0].model_id]

    # ---- joints: every cluster bone, plus its non-cluster ancestors as needed
    bone_ids = [c[0] for c in skin.clusters]
    link = {c[0]: np.asarray(c[4]) for c in skin.clusters}
    mesh_bind = np.asarray(F.mat_mul(skin.clusters[0][4], skin.clusters[0][3]))   # Link x Transform
    cache = {}
    joints = list(bone_ids)
    j_index = {b: i for i, b in enumerate(joints)}
    bind_global = {b: to_m(link[b]) for b in joints}

    # ---- vertices: unique (control point, normal, uv) per polygon vertex
    pos_cp = np.asarray(m.positions, dtype=np.float64)
    pos_w = ((CM @ mesh_bind) @ np.hstack([pos_cp, np.ones((len(pos_cp), 1))]).T).T[:, :3]   # cm -> m
    nmat = np.linalg.inv(mesh_bind[:3, :3]).T
    w4 = np.zeros((len(pos_cp), 4), dtype=np.float64)
    j4 = np.zeros((len(pos_cp), 4), dtype=np.int64)
    infl = [[] for _ in range(len(pos_cp))]
    for (bone, idx, wts, _tr, _tl) in skin.clusters:
        for i, w in zip(idx, wts):
            if w > 0:
                infl[i].append((w, j_index[bone]))
    for i, lst in enumerate(infl):
        lst.sort(reverse=True)
        lst = lst[:4]
        tot = sum(w for w, _ in lst) or 1.0
        for k, (w, j) in enumerate(lst):
            w4[i, k] = w / tot
            j4[i, k] = j

    key_to_v, v_cp, v_n, v_uv, tris_by_mat = {}, [], [], [], {}
    k = 0
    for pi, poly in enumerate(m.polygons):
        corner = []
        for cp in poly:
            n = m.normals[k] if m.normals else (0.0, 1.0, 0.0)
            uv = m.uvs[k] if m.uvs else (0.0, 0.0)
            key = (cp, round(n[0], 5), round(n[1], 5), round(n[2], 5), round(uv[0], 6), round(uv[1], 6))
            v = key_to_v.get(key)
            if v is None:
                v = key_to_v[key] = len(v_cp)
                v_cp.append(cp)
                v_n.append(n)
                v_uv.append(uv)
            corner.append(v)
            k += 1
        mat = m.materials[pi] if pi < len(m.materials) else 0
        for a in range(1, len(corner) - 1):
            tris_by_mat.setdefault(mat, []).append((corner[0], corner[a], corner[a + 1]))
    v_cp = np.asarray(v_cp)
    P = pos_w[v_cp].astype(np.float32)
    N = (nmat @ np.asarray(v_n, dtype=np.float64).T).T
    N = (N / np.linalg.norm(N, axis=1, keepdims=True)).astype(np.float32)
    UV = np.asarray(v_uv, dtype=np.float32)
    UV[:, 1] = 1.0 - UV[:, 1]                       # glTF: origin top-left
    W = w4[v_cp].astype(np.float32)
    J = j4[v_cp].astype(np.uint8 if len(joints) < 256 else np.uint16)
    all_idx = np.asarray([t for lst in tris_by_mat.values() for t in lst], dtype=np.int64)
    TAN = tangents(P.astype(np.float64), N.astype(np.float64), UV.astype(np.float64), all_idx)

    w = G.GlbWriter(GENERATOR, f"{asset['copyright']} ({asset['license']}); converted for GRIDFALL")
    a_pos = w.accessor(P, minmax=True)
    a_nrm = w.accessor(N)
    a_tan = w.accessor(TAN)
    a_uv = w.accessor(UV)
    a_j = w.accessor(J)
    a_w = w.accessor(W)

    # ---- materials + textures
    mat_ids = F.model_materials(sc, m.model_id)
    tex_cfg = asset.get("textures", {})
    gl_mats = []
    for slot, mid in enumerate(mat_ids):
        name = sc.names[mid][0]
        tex = F.material_textures(sc, mid)
        part = name.split("_", 1)[-1]
        size = int(tex_cfg.get(part, tex_cfg.get("*", 512)))
        pbr = {"metallicFactor": 1.0, "roughnessFactor": 1.0}
        mat = {"name": name, "pbrMetallicRoughness": pbr}
        def tex_bytes(prop):
            fn = tex.get(prop)
            if not fn:
                return None
            rel = next((r for r in files if r.split("/")[-1].lower() == fn.lower()), None)
            if rel is None:
                raise SystemExit(f"{asset['id']}: texture {fn} is not listed in the manifest")
            return paint_out(asset, rel.split("/")[-1], _img(files[rel]))
        im = tex_bytes("DiffuseColor")
        if im is not None:
            pbr["baseColorTexture"] = {"index": w.image(jpeg(im, size, 86), "image/jpeg", f"{name}_color")}
        im = tex_bytes("NormalMap")
        if im is not None:
            if asset.get("normal_flip_green"):
                from PIL import ImageOps
                r, g, b = im.convert("RGB").split()
                from PIL import Image
                im = Image.merge("RGB", (r, ImageOps.invert(g), b))
            mat["normalTexture"] = {"index": w.image(jpeg(im, size, 92), "image/jpeg", f"{name}_normal")}
        im = tex_bytes("SpecularColor")
        if im is not None:
            pbr["metallicRoughnessTexture"] = {"index": w.image(spec_to_metal_rough(im, min(size, 512)),
                                                                 "image/jpeg", f"{name}_mr")}
        else:
            pbr["metallicFactor"], pbr["roughnessFactor"] = 0.0, 0.7
        if "opacity" in name.lower() or "hair" in name.lower():
            mat["alphaMode"] = "MASK"
            mat["alphaCutoff"] = 0.5
        gl_mats.append(mat)
        report.setdefault("materials", []).append({"name": name, "size": size})
    w.j["materials"] = gl_mats

    prims = []
    tri_total = 0
    for mat, tris in sorted(tris_by_mat.items()):
        ind = np.asarray(tris, dtype=np.uint32 if len(P) > 65535 else np.uint16).reshape(-1)
        tri_total += len(tris)
        prims.append({"attributes": {"POSITION": a_pos, "NORMAL": a_nrm, "TANGENT": a_tan, "TEXCOORD_0": a_uv,
                                     "JOINTS_0": a_j, "WEIGHTS_0": a_w},
                      "indices": w.accessor(ind, target=G.ELEMENT_ARRAY_BUFFER), "material": int(mat)})
    w.j["meshes"].append({"name": asset["id"], "primitives": prims})

    # ---- skeleton nodes (local = parent bind^-1 x bind)
    node_of = {}
    for b in joints:
        par = sc.model_parent(b)
        while par is not None and par not in j_index:
            par = sc.model_parent(par)
        local = bind_global[b] if par is None else np.linalg.inv(bind_global[par]) @ bind_global[b]
        t, q, s = G.mat_to_trs(local)
        node_of[b] = w.node(name=sc.names[b][0], translation=[float(x) for x in t],
                            rotation=[float(x) for x in q], scale=[float(x) for x in s])
    roots = []
    for b in joints:
        par = sc.model_parent(b)
        while par is not None and par not in j_index:
            par = sc.model_parent(par)
        if par is None:
            roots.append(node_of[b])
        else:
            w.j["nodes"][node_of[par]].setdefault("children", []).append(node_of[b])
    ibm = np.stack([np.linalg.inv(bind_global[b]).T.reshape(-1) for b in joints]).astype(np.float32)  # column-major
    w.j["skins"].append({"name": asset["id"] + "_skin", "joints": [node_of[b] for b in joints],
                         "inverseBindMatrices": w.accessor(ibm, kind="MAT4", target=None),
                         "skeleton": roots[0]})
    mesh_node = w.node(name=asset["id"], mesh=0, skin=0)
    w.j["scenes"][0]["nodes"] = roots + [mesh_node]
    report.update({"vertices": int(len(P)), "triangles": int(tri_total), "joints": len(joints),
                   "height_m": float(P[:, 1].max() - P[:, 1].min())})
    return w.to_bytes()


# ---------------------------------------------------------------------------
#  props (glTF binaries re-used as-is) and HDR environments
# ---------------------------------------------------------------------------

def recompress_glb(data, max_size):
    """Re-encodes a GLB's embedded images (<= max_size, JPEG unless they carry alpha)."""
    import struct as _st
    j, binchunk = G.read_glb(data)
    image_views = {img["bufferView"]: img for img in j.get("images", []) if "bufferView" in img}
    out = bytearray()
    for vi, v in enumerate(j["bufferViews"]):
        start = v.get("byteOffset", 0)
        chunk = binchunk[start:start + v["byteLength"]]
        if vi in image_views:
            im = _img(chunk)
            if im.mode in ("RGBA", "LA") and np.asarray(im.getchannel("A")).min() < 250:
                from PIL import Image
                if max(im.size) > max_size:
                    im = im.resize((max_size, max_size), Image.LANCZOS)
                b = io.BytesIO(); im.save(b, "PNG", optimize=True); chunk = b.getvalue()
                image_views[vi]["mimeType"] = "image/png"
            else:
                chunk = jpeg(im, max_size, 88)
                image_views[vi]["mimeType"] = "image/jpeg"
        while len(out) % 4:
            out.append(0)
        v["byteOffset"] = len(out)
        v["byteLength"] = len(chunk)
        out += chunk
    while len(out) % 4:
        out.append(0)
    j["buffers"] = [{"byteLength": len(out)}]
    js = json.dumps(j, separators=(",", ":")).encode()
    while len(js) % 4:
        js += b" "
    total = 12 + 8 + len(js) + 8 + len(out)
    res = bytearray(_st.pack("<III", 0x46546C67, 2, total))
    res += _st.pack("<II", len(js), 0x4E4F534A) + js
    res += _st.pack("<II", len(out), 0x004E4942) + out
    return bytes(res)


def convert_copy(asset, files, report):
    rel = asset["use"]
    data = files[rel]
    if rel.endswith(".glb"):
        if asset.get("max_texture"):
            data = recompress_glb(data, int(asset["max_texture"]))
        j, _ = G.read_glb(data)
        report.update({"meshes": len(j.get("meshes", [])), "images": len(j.get("images", []))})
    elif rel.endswith(".hdr"):
        head = data[:200].split(b"\n")
        if not data.startswith(b"#?RADIANCE") and not data.startswith(b"#?RGBE"):
            raise SystemExit(f"{asset['id']}: not a Radiance HDR")
        dims = next((h for h in data[:400].split(b"\n") if h.startswith(b"-Y")), b"")
        report.update({"dims": dims.decode()})
        del head
    return data


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pin", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--only")
    args = ap.parse_args()
    man = json.load(open(MANIFEST))
    allowed = set(man["allowed_licenses"])
    if args.check:
        import subprocess
        return subprocess.call([sys.executable, os.path.join(ROOT, "tools", "ci", "check_assets.py")])
    lock = json.load(open(LOCK)) if os.path.exists(LOCK) else {"outputs": {}}
    for asset in man["assets"]:
        if args.only and asset["id"] != args.only:
            continue
        if asset["license"] not in allowed:
            raise SystemExit(f"{asset['id']}: licence {asset['license']} is not on the allow-list {sorted(allowed)}")
        files = source_files(asset, args.pin)
        report = {}
        if asset["kind"] == "character":
            out = convert_character(asset, files, report)
        else:
            out = convert_copy(asset, files, report)
        dest = os.path.join(ROOT, asset["out"])
        os.makedirs(os.path.dirname(dest), exist_ok=True)
        with open(dest, "wb") as f:
            f.write(out)
        lock["outputs"][asset["out"]] = {"sha256": sha256(out), "bytes": len(out), "asset": asset["id"],
                                         "license": asset["license"], "report": report}
        print(f"  {asset['id']:<22} {asset['license']:<10} -> {asset['out']} ({len(out) // 1024} KiB) {report}")
    if args.pin:
        with open(MANIFEST, "w") as f:
            json.dump(man, f, indent=2)
            f.write("\n")
    os.makedirs(ART, exist_ok=True)
    with open(LOCK, "w") as f:
        json.dump(lock, f, indent=2, sort_keys=True)
        f.write("\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
