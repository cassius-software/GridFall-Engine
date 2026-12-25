#!/usr/bin/env python3
"""Original placeholder-art generator for GRIDFALL.

Produces the placeholder art - characters (kira / grid_police / grid_atu),
the lantern prop and the Rainline night-alley HDRI - as ORIGINAL artwork
dedicated CC0-1.0 (public domain). Nothing here is third-party or derived
from third-party work, so the studio can redistribute and sell it as-is.

The characters are procedurally built figures in the game's own stealth style;
the lantern mirrors the original model's fixed dimensions (pole at the model
origin, arm towards +X, lamp hung at (9.58, 18.0, 0), pole top 25.85) so the
studio's packing math keeps working; the HDRI is a night rain alley sky.

Pure Python (no numpy, no network), deterministic (same seed -> same bytes).

    python3 tools/assets/build_placeholders.py
"""

from __future__ import annotations

import hashlib
import json
import math
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))

ART = os.path.join(ROOT, "content", "art")
LOCK = os.path.join(ART, "art.lock.json")
MANIFEST = os.path.join(HERE, "manifest.json")
TP = os.path.join(ROOT, "docs", "THIRD_PARTY.md")
LIC_EVIDENCE = os.path.join(ROOT, "docs", "licenses", "placeholder-art-CC0.txt")

GEN = "GRIDFALL placeholder art generator v1.1 (CC0-1.0 original artwork)"
ARRAY_BUFFER = 34962
ELEMENT_ARRAY_BUFFER = 34963

# ---------------------------------------------------------------- noise ----
def _hash2(x, y):
    h = (x * 0x45D9F3B + y * 0xC60D2E5 + 0x9E3779B9) & 0xFFFFFFFF
    h ^= h >> 16
    h = (h * 0x85EBCA6B) & 0xFFFFFFFF
    h ^= h >> 13
    return (h & 0xFFFFFFFF) / 0x100000000


def _smooth(t):
    return t * t * (3.0 - 2.0 * t)


def noise2(x, y):
    xi, yi = math.floor(x), math.floor(y)
    xf, yf = x - xi, y - yi
    u, v = _smooth(xf), _smooth(yf)
    a, b = _hash2(xi, yi), _hash2(xi + 1, yi)
    c, d = _hash2(xi, yi + 1), _hash2(xi + 1, yi + 1)
    return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v


def fbm(x, y, octaves=4):
    s, a, n = 0.0, 1.0, 0.0
    for _ in range(octaves):
        s += a * noise2(x, y)
        n += a
        a *= 0.5
        x *= 2.0
        y *= 2.0
    return s / n


# ------------------------------------------------------------ png ----------
def png_rgb(w, h, px):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        for x in range(w):
            r, g, b = px[y][x]
            raw += bytes((r, g, b))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr)
            + chunk(b"IDAT", zlib.compress(bytes(raw), 5)) + chunk(b"IEND", b""))


# ---------------------------------------------------------- textures -------
def tex_noise(w, h, seed, base, amp=0.12):
    px = []
    for y in range(h):
        row = []
        for x in range(w):
            n = fbm(x / 7.0 + seed * 11.3, y / 7.0, 3)
            n2 = fbm(x / 2.3 + seed * 3.7, y / 2.3, 2)
            k = 1.0 + (n - 0.5) * 2.0 * amp + (n2 - 0.5) * amp * 0.55
            row.append((max(0, min(255, int(base[0] * 255 * k))),
                        max(0, min(255, int(base[1] * 255 * k))),
                        max(0, min(255, int(base[2] * 255 * k)))))
        px.append(row)
    return px


def tex_flat(w, h, color):
    px = [int(max(0, min(255, color[i] * 255))) for i in range(3)]
    row = [(px[0], px[1], px[2]) for _ in range(w)]
    return [list(row) for _ in range(h)]


# ---------------------------------------------------------- textures2 ----
def tex_weave(w, h, seed, base, amp=0.10):
    """Fabric: multi-octave fbm + a visible weave grid, so the body reads as
    cloth under specular light instead of a flat plastic sleeve."""
    px = []
    for y in range(h):
        row = []
        for x in range(w):
            n = fbm(x / 9.0 + seed * 11.3, y / 9.0, 3)
            weave = 0.5 + 0.5 * math.sin(x * 0.9 + n * 3.0) * math.sin(y * 0.9 + n * 3.0 + 1.7)
            k = (1.0 + (n - 0.5) * 2.0 * amp) * (0.92 + 0.08 * weave)
            row.append((max(0, min(255, int(base[0] * 255 * k))),
                        max(0, min(255, int(base[1] * 255 * k))),
                        max(0, min(255, int(base[2] * 255 * k)))))
        px.append(row)
    return px


def tex_normal(w, h, seed, scale=0.9):
    """Flat-ish tangent-space normal map (glTF +z out, center flat).
    Gentle weave bump + fbm perturbation: the fabric under specular light."""
    px = []
    for y in range(h):
        row = []
        for x in range(w):
            weave = 0.5 + 0.5 * math.sin(x * scale + noise2(x / 7.0 + seed, y / 7.0) * 4.0) * math.sin(y * scale + 1.7)
            nx = (fbm(x / 5.0 + seed, y / 5.0, 3) - 0.5) * 0.66 + (weave - 0.5) * 0.36
            ny = (fbm(x / 5.0 + seed * 1.7, y / 5.0, 3) - 0.5) * 0.66 + (1.0 - weave) * 0.22
            nx = max(-0.9, min(0.9, nx)); ny = max(-0.9, min(0.9, ny))
            nz = math.sqrt(max(0.02, 1.0 - nx * nx - ny * ny))
            row.append((int((nx * 0.5 + 0.5) * 255), int((ny * 0.5 + 0.5) * 255), int((nz * 0.5 + 0.5) * 255)))
        px.append(row)
    return px


def tex_scratch(w, h, seed, base, amp=0.16):
    """Hard-surface (armor) scratches: coarse noise with etched streaks."""
    px = []
    for y in range(h):
        row = []
        for x in range(w):
            n = fbm(x / 7.0 + seed * 11.3, y / 7.0, 3)
            streak = 1.0 if _hash2(int(x / 5.0) + seed * 31, int(y / 24.0) + seed * 17) > 0.72 else 0.55
            k = (1.0 + (n - 0.5) * 2.0 * amp) * streak
            row.append((max(0, min(255, int(base[0] * 255 * k))),
                        max(0, min(255, int(base[1] * 255 * k))),
                        max(0, min(255, int(base[2] * 255 * k)))))
        px.append(row)
    return px


# ---------------------------------------------------------- hdr ------------
def hdr_encode(pixels, w, h):
    """Radiance RGBE with RLE scanlines. pixels: list of h rows of w (r,g,b) floats."""
    def rle_channel(scan, w):
        out = bytearray()
        i = 0
        while i < w:
            j = i
            while j < w and scan[j] == scan[i] and j - i < 127:
                j += 1
            if j - i >= 2:
                out.append(128 + (j - i))
                out.append(scan[i])
                i = j
            else:
                out.append(1)
                out.append(scan[i])
                i += 1
        return bytes(out)

    out = bytearray()
    out += b"#?RGBE\n"
    out += b"# rainline night alley - original placeholder sky (CC0-1.0)\n"
    out += b"FORMAT=32-bit_rle_rgbe\n"
    out += b"\n"
    out += f"-Y {h} +X {w}\n".encode()
    for y in range(h):
        scan = []
        for x in range(w):
            r, g, b = pixels[y][x]
            mx = max(r, g, b)
            if mx <= 1e-6:
                scan.append((0, 0, 0, 0))
                continue
            e = int(math.floor(math.log2(mx / 128.0))) + 136
            e = max(1, min(254, e))
            f = 2.0 ** (e - 136)
            scan.append((max(0, min(255, int(round(r / f)))),
                         max(0, min(255, int(round(g / f)))),
                         max(0, min(255, int(round(b / f)))),
                         e))
        pre = bytes((2, 2, (w >> 8) & 0xFF, w & 0xFF))
        out += pre
        for c in range(4):
            out += rle_channel([s[c] for s in scan], w)
    return bytes(out)


def env_pixels(w, h):
    """Rainline night-alley environment dome: warm haze at the horizon, a deep
    slate zenith with a thin moonlit band, vertical rain-haze streaks, a sparse
    star field high up, and distant window lights clustered toward the
    alley-side bands. Pure pixel-space (no real geometry) - the studio only
    uses this as IBL, so the emissive content must be a smooth glow, not shapes."""
    lights = []
    for i in range(170):
        u = (i * 0.61803 + 0.137) % 1.0
        v = 0.37 + 0.20 * fbm(u * 3.1 + 2.0, i * 0.311, 3)
        # cluster the bright windows toward the two alley-side bands
        if _hash2(i, 17) < 0.62:
            u = 0.06 + 0.19 * fbm(i * 0.017, 1.3, 3) if _hash2(i, 23) < 0.5 else 0.74 + 0.19 * fbm(i * 0.019, 5.1, 3)
        lights.append((u * w, v * h, 3.4 + 11.0 * _hash2(i, 11)))
    out = []
    for y in range(h):
        row = []
        v = y / h
        # base vertical gradient: compact horizon glow, deep slate zenith
        horizon = math.exp(-((v - 0.485) ** 2) / 0.042)
        moonband = math.exp(-((v - 0.045) ** 2) / 0.030)
        for x in range(w):
            u = x / w
            slate = fbm(u * 6.0 + 1.7, v * 9.0 + 0.6, 3)      # clouded slate
            streak = fbm(u * 2.3 + 4.0, v * 26.0 + 0.3, 2)    # vertical rain haze
            r = 0.011 + horizon * (0.030 + 0.021 * slate)
            g = 0.013 + horizon * (0.034 + 0.019 * slate)
            b = 0.030 + horizon * (0.052 + 0.026 * slate)
            # thin moonlit haze high in the dome
            r += 0.019 * moonband * (0.7 + 0.6 * slate)
            g += 0.023 * moonband * (0.7 + 0.6 * slate)
            b += 0.037 * moonband * (0.7 + 0.6 * slate)
            # vertical rain-streak modulation
            r += 0.007 * streak * slate
            g += 0.008 * streak * slate
            b += 0.012 * streak * slate
            # sparse stars in the top third
            if v < 0.33:
                st = _hash2(x, y)
                if st > 0.9962:
                    r += 0.90
                    g += 1.00
                    b += 1.22
            for (lx, ly, li) in lights:
                dx = (x - lx) / (w * 0.013)
                dy = (y - ly) / (h * 0.011)
                d2 = dx * dx + dy * dy
                if d2 < 20.0:
                    out_ = math.exp(-d2)
                    r += li * out_
                    g += li * 0.62 * out_
                    b += li * 0.28 * out_
            # alley floor: dark wet bottom with a sheen gradient toward the horizon
            if v > 0.575:
                k = min(1.0, (v - 0.575) / 0.225)
                r = r * (1.0 - k) + 0.0065 * k
                g = g * (1.0 - k) + 0.0085 * k
                b = b * (1.0 - k) + 0.0125 * k
            row.append((r, g, b))
        out.append(row)
    return out


# ---------------------------------------------------------- geometry -----
def lathe_segment(a, b, profile, radial, cap_top=False, cap_bottom=False):
    """Tube along segment a->b. profile: [(t, r)] with t in [0,1].

    Returns (pos, nrm, uv, idx) — flat triples/pairs, outward CCW.
    """
    axis = [b[i] - a[i] for i in range(3)]
    L = math.sqrt(sum(x * x for x in axis))
    if L < 1e-12:
        return [], [], [], []
    axis = [x / L for x in axis]
    if abs(axis[1]) < 0.95:
        ref = [0.0, 1.0, 0.0]
    else:
        ref = [0.0, 0.0, 1.0]
    u = [ref[1] * axis[2] - ref[2] * axis[1], ref[2] * axis[0] - ref[0] * axis[2],
         ref[0] * axis[1] - ref[1] * axis[0]]
    lu = math.sqrt(sum(x * x for x in u))
    u = [x / lu for x in u]
    v = [axis[1] * u[2] - axis[2] * u[1], axis[2] * u[0] - axis[0] * u[2],
         axis[0] * u[1] - axis[1] * u[0]]

    pos, nrm, uv, idx = [], [], [], []
    rings = []
    for i, (t, r) in enumerate(profile):
        center = [a[0] + axis[0] * L * t, a[1] + axis[1] * L * t, a[2] + axis[2] * L * t]
        base = len(pos)
        for k in range(radial):
            ang = 2.0 * math.pi * k / radial
            dirv = [u[0] * math.cos(ang) + v[0] * math.sin(ang),
                    u[1] * math.cos(ang) + v[1] * math.sin(ang),
                    u[2] * math.cos(ang) + v[2] * math.sin(ang)]
            pos.append([center[0] + dirv[0] * r, center[1] + dirv[1] * r, center[2] + dirv[2] * r])
            nrm.append(dirv)
            uv.append([k / radial, t])
        rings.append(base)

    def emit(p, q, r, ref):
        p0, p1, p2 = pos[p], pos[q], pos[r]
        cx = p1[0] - p0[0]
        cy = p1[1] - p0[1]
        cz = p1[2] - p0[2]
        fx = p2[0] - p0[0]
        fy = p2[1] - p0[1]
        fz = p2[2] - p0[2]
        n = [cy * fz - cz * fy, cz * fx - cx * fz, cx * fy - cy * fx]
        if n[0] * ref[0] + n[1] * ref[1] + n[2] * ref[2] < 0.0:
            idx.append(r); idx.append(q); idx.append(p)
        else:
            idx.append(p); idx.append(q); idx.append(r)

    for i in range(len(profile) - 1):
        r0, r1 = rings[i], rings[i + 1]
        for k in range(radial):
            kn = (k + 1) % radial
            radial_dir = [nrm[r0 + k][0] + nrm[r1 + k][0],
                          nrm[r0 + k][1] + nrm[r1 + k][1],
                          nrm[r0 + k][2] + nrm[r1 + k][2]]
            emit(r0 + k, r1 + k, r1 + kn, radial_dir)
            emit(r0 + k, r1 + kn, r0 + kn, radial_dir)

    def cap(base_ring, t, sign):
        center = [a[0] + axis[0] * L * t, a[1] + axis[1] * L * t, a[2] + axis[2] * L * t]
        nrm_out = axis if sign > 0 else [-x for x in axis]
        center_v = len(pos)
        pos.append(center)
        nrm.append(nrm_out)
        uv.append([0.5, 0.5])
        ring_base = rings[base_ring]
        for k in range(radial):
            kn = (k + 1) % radial
            if sign > 0:
                emit(ring_base + k, ring_base + kn, center_v, nrm_out)
            else:
                emit(ring_base + k, center_v, ring_base + kn, nrm_out)

    if cap_top:
        cap(len(profile) - 1, profile[-1][0], +1)
    if cap_bottom:
        cap(0, profile[0][0], -1)

    return pos, nrm, uv, idx


def box_part(center, half, uv_scale=1.0):
    """Axis-aligned box. Returns (pos, nrm, uv, idx) with outward CCW faces."""
    cx, cy, cz = center
    hx, hy, hz = half
    pos, nrm, uv, idx = [], [], [], []

    faces = [
        ([1, 0, 0],  [(cx+hx, cy-hy, cz-hz), (cx+hx, cy-hy, cz+hz), (cx+hx, cy+hy, cz+hz), (cx+hx, cy+hy, cz-hz)]),
        ([-1, 0, 0], [(cx-hx, cy-hy, cz+hz), (cx-hx, cy-hy, cz-hz), (cx-hx, cy+hy, cz-hz), (cx-hx, cy+hy, cz+hz)]),
        ([0, 1, 0],  [(cx-hx, cy+hy, cz-hz), (cx+hx, cy+hy, cz-hz), (cx+hx, cy+hy, cz+hz), (cx-hx, cy+hy, cz+hz)]),
        ([0, -1, 0], [(cx-hx, cy-hy, cz+hz), (cx+hx, cy-hy, cz+hz), (cx+hx, cy-hy, cz-hz), (cx-hx, cy-hy, cz-hz)]),
        ([0, 0, 1],  [(cx-hx, cy-hy, cz+hz), (cx+hx, cy-hy, cz+hz), (cx+hx, cy+hy, cz+hz), (cx-hx, cy+hy, cz+hz)]),
        ([0, 0, -1], [(cx+hx, cy-hy, cz-hz), (cx-hx, cy-hy, cz-hz), (cx-hx, cy+hy, cz-hz), (cx+hx, cy+hy, cz-hz)]),
    ]

    def emit_tri(p, q, r, out):
        p0, p1, p2 = pos[p], pos[q], pos[r]
        cx1 = p1[0] - p0[0]
        cy1 = p1[1] - p0[1]
        cz1 = p1[2] - p0[2]
        fx = p2[0] - p0[0]
        fy = p2[1] - p0[1]
        fz = p2[2] - p0[2]
        n = [cy1 * fz - cz1 * fy, cz1 * fx - cx1 * fz, cx1 * fy - cy1 * fx]
        if n[0] * out[0] + n[1] * out[1] + n[2] * out[2] < 0.0:
            idx.append(r); idx.append(q); idx.append(p)
        else:
            idx.append(p); idx.append(q); idx.append(r)

    for out, corners in faces:
        base = len(pos)
        for (x, y, z), (u, v) in zip(corners, [(0.0, 0.0), (1.0, 0.0), (1.0, 1.0), (0.0, 1.0)]):
            pos.append([x, y, z])
            nrm.append(list(out))
            uv.append([u * uv_scale, v * uv_scale])
        emit_tri(base, base + 1, base + 2, out)
        emit_tri(base, base + 2, base + 3, out)

    return pos, nrm, uv, idx


def merged_part(list_of_parts):
    pos, nrm, uv, idx = [], [], [], []
    for p in list_of_parts:
        base = len(pos)
        pos.extend(p[0])
        nrm.extend(p[1])
        uv.extend(p[2])
        idx.extend(base + x for x in p[3])
    return pos, nrm, uv, idx


def weights_for_part(part, pairs):
    """pairs: [(joint_index, weight)] - uniform for the whole part."""
    s = sum(w for _, w in pairs)
    joints = [0, 0, 0, 0]
    ws = [0.0, 0.0, 0.0, 0.0]
    for k, (j, w) in enumerate(pairs):
        joints[k] = j
        ws[k] = w / s
    n = len(part[0])
    out = []
    for _ in range(n):
        out.append((joints, ws))
    return out


# ---------------------------------------------------------- glTF -----------
class GlbBuilder:
    def __init__(self, generator):
        self.j = {
            "asset": {"version": "2.0", "generator": generator},
            "scene": 0,
            "scenes": [{"nodes": []}],
            "nodes": [], "meshes": [], "accessors": [], "bufferViews": [], "buffers": [],
            "materials": [], "textures": [], "images": [], "samplers": [], "skins": [],
        }
        self.bin = bytearray()

    def _view(self, data, target=None):
        while len(self.bin) % 4:
            self.bin.append(0)
        v = {"buffer": 0, "byteOffset": len(self.bin), "byteLength": len(data)}
        if target:
            v["target"] = target
        self.bin += data
        self.j["bufferViews"].append(v)
        return len(self.j["bufferViews"]) - 1

    def accessor(self, data, component_type, ncomp, count, target=None):
        bv = self._view(data, target)
        acc = {"bufferView": bv, "componentType": component_type, "count": count,
               "type": {1: "SCALAR", 2: "VEC2", 3: "VEC3", 4: "VEC4", 16: "MAT4"}[ncomp]}
        self.j["accessors"].append(acc)
        return len(self.j["accessors"]) - 1

    def image(self, data, mime):
        self.j["images"].append({"bufferView": self._view(data), "mimeType": mime})
        if not self.j["samplers"]:
            self.j["samplers"].append({"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497})
        self.j["textures"].append({"source": len(self.j["images"]) - 1, "sampler": 0})
        return len(self.j["textures"]) - 1

    def material(self, name, color, texture=None, metallic=0.0, roughness=0.9,
                 emissive_texture=None, emissive_factor=None, normal=None):
        m = {"name": name,
             "pbrMetallicRoughness": {"baseColorFactor": list(color) + [1.0],
                                      "metallicFactor": metallic,
                                      "roughnessFactor": roughness}}
        if texture is not None:
            m["pbrMetallicRoughness"]["baseColorTexture"] = {"index": texture}
        if normal is not None:
            m["normalTexture"] = {"index": normal, "texCoord": 0}
        if emissive_texture is not None:
            m["emissiveTexture"] = {"index": emissive_texture, "texCoord": 0}
        if emissive_factor is not None:
            m["emissiveFactor"] = emissive_factor
        self.j["materials"].append(m)
        return len(self.j["materials"]) - 1

    def node(self, **kw):
        self.j["nodes"].append({k: v for k, v in kw.items() if v is not None})
        return len(self.j["nodes"]) - 1

    def mesh(self, primitives):
        self.j["meshes"].append({"primitives": primitives})
        return len(self.j["meshes"]) - 1

    def skin(self, joints, ibm_bytes):
        acc = self.accessor(ibm_bytes, 5126, 16, len(joints))
        self.j["skins"].append({"joints": joints, "inverseBindMatrices": acc})
        return len(self.j["skins"]) - 1

    def finalize(self, root_children):
        j = self.j
        j["scenes"] = [{"nodes": [0]}]
        j["buffers"] = [{"byteLength": len(self.bin)}]
        keep = [k for k in j if not (j[k] == [] and k not in ("scenes",))]
        slim = {k: j[k] for k in keep}
        while len(self.bin) % 4:
            self.bin.append(0)
        js = json.dumps(slim, separators=(",", ":")).encode()
        while len(js) % 4:
            js += b" "
        total = 12 + 8 + len(js) + 8 + len(self.bin)
        out = bytearray(struct.pack("<III", 0x46546C67, 2, total))
        out += struct.pack("<II", len(js), 0x4E4F534A) + js
        out += struct.pack("<II", len(self.bin), 0x004E4942) + self.bin
        return bytes(out)


# ---------------------------------------------------------- skeleton -----
CORE_SPEC = [
    ("Pelvis",    None,        [0.0, 0.93, 0.0]),
    ("Spine",     "Pelvis",    [0.0, 0.16, 0.0]),
    ("Spine1",    "Spine",     [0.0, 0.18, 0.0]),
    ("Spine2",    "Spine1",    [0.0, 0.13, 0.0]),
    ("Head",      "Spine2",    [0.0, 0.17, 0.0]),
    ("LUpperArm", "Spine2",    [0.235, -0.02, 0.0]),
    ("LForearm",  "LUpperArm", [0.0, -0.30, 0.0]),
    ("LHand",     "LForearm",  [0.0, -0.27, 0.0]),
    ("RUpperArm", "Spine2",    [-0.235, -0.02, 0.0]),
    ("RForearm",  "RUpperArm", [0.0, -0.30, 0.0]),
    ("RHand",     "RForearm",  [0.0, -0.27, 0.0]),
    ("LThigh",    "Pelvis",    [0.105, -0.02, 0.0]),
    ("LCalf",     "LThigh",    [0.0, -0.39, 0.0]),
    ("LFoot",     "LCalf",     [0.0, -0.39, 0.0]),
    ("RThigh",    "Pelvis",    [-0.105, -0.02, 0.0]),
    ("RCalf",     "RThigh",    [0.0, -0.39, 0.0]),
    ("RFoot",     "RCalf",     [0.0, -0.39, 0.0]),
]

# 63 articulation joints on the same bones, extra name planes. Zero skin
# weight in this placeholder; kept so the rig matches the 80-joint skeleton
# the studio was built against.
EXTRA_SPEC = []
for side in ("L", "R"):
    for finger in ("Index", "Middle", "Ring", "Pinky", "Thumb"):
        parent = f"{side}Hand"
        for seg, mid, t in (("Base", None, (0.0, 0.0, 0.0)), ("Proxi", "Base", (0.0, -0.05, 0.0)),
                            ("Distal", "Proxi", (0.0, -0.04, 0.0)), ("Tip", "Distal", (0.0, -0.04, 0.0))):
            name = f"{side}Finger{finger}{seg}"
            if mid is None:
                parent_name = f"{side}Hand"
            else:
                parent_name = f"{side}Finger{finger}{mid}"
            EXTRA_SPEC.append((name, parent_name, list(t)))
EXTRA_SPEC += [
    ("Neck", "Spine2", [0.0, 0.02, 0.0]),
    ("Jaw", "Head", [0.0, -0.03, 0.045]),
    ("LShoulder", "Spine2", [0.17, 0.09, 0.0]),
    ("RShoulder", "Spine2", [-0.17, 0.09, 0.0]),
    ("LElbow", "LUpperArm", [0.0, -0.30, 0.0]),
    ("RElbow", "RUpperArm", [0.0, -0.30, 0.0]),
    ("LWrist", "LForearm", [0.0, -0.26, 0.0]),
    ("RWrist", "RForearm", [0.0, -0.26, 0.0]),
    ("LKnee", "LCalf", [0.0, 0.02, 0.02]),
    ("RKnee", "RCalf", [0.0, 0.02, 0.02]),
    ("LAnkle", "LCalf", [0.0, -0.06, 0.0]),
    ("RAnkle", "RCalf", [0.0, -0.06, 0.0]),
    ("LClavicle", "LShoulder", [0.03, 0.02, 0.0]),
    ("RClavicle", "RShoulder", [-0.03, 0.02, 0.0]),
    ("Spine3", "Spine2", [0.0, 0.10, 0.0]),
    ("Spine4", "Spine3", [0.0, 0.10, 0.0]),
    ("Neck2", "Spine4", [0.0, 0.06, 0.0]),
    ("LHeel", "LAnkle", [0.0, -0.02, 0.03]),
    ("RHeel", "RAnkle", [0.0, -0.02, 0.03]),
    ("LToe", "LHeel", [0.0, -0.02, 0.13]),
    ("RToe", "RHeel", [0.0, -0.02, 0.13]),
    ("LSole", "LFoot", [0.0, -0.03, 0.10]),
    ("RSole", "RFoot", [0.0, -0.03, 0.10]),
]


def build_skeleton_spec():
    spec = []
    for (nm, bp, t) in CORE_SPEC:
        spec.append({"name": nm, "parent": bp, "t": list(t)})
    for (nm, bp, t) in EXTRA_SPEC:
        spec.append({"name": nm, "parent": bp, "t": list(t)})
    if len(spec) != 80:
        raise RuntimeError(f"skeleton spec is {len(spec)} joints, expected 80")
    names = {b["name"] for b in spec}
    if len(names) != 80:
        raise RuntimeError("duplicate joint names")
    # resolve parents to indices
    idx = {b["name"]: i for i, b in enumerate(spec)}
    for i, b in enumerate(spec):
        bp = b["parent"]
        b["parent_idx"] = None if bp is None else idx[bp]
    # check acyclicity via topological order
    seen = set()
    def ok(i, depth=0):
        if depth > 200:
            raise RuntimeError("cycle in skeleton")
        if i in seen:
            return True
        seen.add(i)
        p = spec[i]["parent_idx"]
        if p is not None:
            ok(p, depth + 1)
        return True
    for i in range(80):
        ok(i)
    return spec


def world_rest(spec):
    world = [None] * len(spec)
    for i, b in enumerate(spec):
        if b["parent_idx"] is None:
            world[i] = list(b["t"])
        else:
            w = world[b["parent_idx"]]
            world[i] = [w[0] + b["t"][0], w[1] + b["t"][1], w[2] + b["t"][2]]
    return world


# ------------------------------------------------ character building -----
def select_skeleton(name):
    return build_skeleton_spec()


def _bone_index(skeleton, name):
    for i, b in enumerate(skeleton):
        if b["name"] == name:
            return i
    raise KeyError(name)


def character_glb(spec):
    """spec: id, body, head, gear, accent (colours), girth."""
    skeleton = select_skeleton(spec["id"])
    skin_index = {b["name"]: i for i, b in enumerate(skeleton)}

    B = GlbBuilder(GEN)

    def pt(name):
        return skin_index[name]

    # nodes: 0 = root (empty); 1..80 = named joints; 81 = mesh node
    root_node_id = B.node(name="root")          # 0
    joint_node_ids = []
    for b in skeleton:
        nid = B.node(name=b["name"], translation=b["t"])
        joint_node_ids.append(nid)
    mesh_node_id = B.node(name="mesh")          # 81

    # wire the parent chain: mesh node -> root joints (Pelvis only), each joint -> its parent joint
    root_children = [joint_node_ids[i] for i, b in enumerate(skeleton) if b["parent_idx"] is None]
    for i, b in enumerate(skeleton):
        p = b["parent_idx"]
        if p is not None:
            pn = joint_node_ids[p]
            B.j["nodes"][pn].setdefault("children", []).append(joint_node_ids[i])
    B.j["nodes"][mesh_node_id] = {"name": "mesh", "mesh": 0, "skin": 0, "children": root_children}
    B.j["nodes"][root_node_id] = {"name": "root", "children": [mesh_node_id]}

    # rest world positions + IBM
    ws = world_rest(skeleton)
    joint_parent_names = [None] * 80
    for i, b in enumerate(skeleton):
        joint_parent_names[i] = b["parent"]

    # materials + procedural textures, shared across all five (v1.1: fabric
    # albedo, flat normal map, scratched armor albedo, flat emissive strip)
    tex = png_rgb(512, 512, tex_weave(512, 512, seed=17, base=(0.92, 0.92, 0.92), amp=0.07))
    tex_idx = B.image(tex, "image/png")
    tex_n = png_rgb(256, 256, tex_normal(256, 256, seed=17))
    tex_n_idx = B.image(tex_n, "image/png")
    tex_a = png_rgb(256, 256, tex_scratch(256, 256, seed=47, base=(0.86, 0.86, 0.86), amp=0.06))
    tex_a_idx = B.image(tex_a, "image/png")
    tex_e = png_rgb(16, 16, tex_flat(16, 16, (1.0, 1.0, 1.0)))
    tex_e_idx = B.image(tex_e, "image/png")

    mat_body = B.material("body", spec["body"], tex_idx, metallic=0.05, roughness=0.88, normal=tex_n_idx)
    mat_head = B.material("head", spec["head"], tex_idx, metallic=0.10, roughness=0.62, normal=tex_n_idx)
    mat_gear = B.material("gear", spec["gear"], tex_a_idx, metallic=0.38, roughness=0.58)
    mat_accent = B.material("accent", spec["accent"], tex_a_idx, metallic=0.12, roughness=0.52)
    # the visor glow tracks the accent (venom-green on Kira, police red-orange
    # on the patrols, emerald on the ATU) so each operative reads its role
    ac = spec["accent"]
    mat_visor = B.material("visor", spec["accent"], tex_e_idx, metallic=0.55, roughness=0.28,
                           emissive_texture=tex_e_idx, emissive_factor=[ac[0] * 1.55, ac[1] * 1.15, ac[2] * 1.15])

    # ----- geometry -----
    girth = spec.get("girth", 1.0)

    # torso / neck / head
    torso = lathe_segment([0.0, 0.90, 0.0], [0.0, 1.44, 0.0],
                          [(0.0, 0.145 * girth), (0.20, 0.162 * girth), (0.45, 0.186 * girth),
                           (0.70, 0.172 * girth), (0.85, 0.098 * girth), (1.0, 0.058 * girth)], 16,
                          cap_bottom=True, cap_top=False)
    neck = lathe_segment([0.0, 1.42, 0.0], [0.0, 1.565, 0.0],
                         [(0.0, 0.070 * girth), (1.0, 0.058 * girth)], 14, cap_bottom=True)
    head_part = lathe_segment([0.0, 1.545, 0.0], [0.0, 1.80, 0.0],
                              [(0.0, 0.075 * girth), (0.35, 0.108 * girth), (0.72, 0.100 * girth),
                               (1.0, 0.055 * girth)], 18, cap_top=True, cap_bottom=True)

    def arm_parts(side):
        sx = 1.0 if side == "L" else -1.0
        upper = lathe_segment([sx * 0.235, 1.40, 0.0], [sx * 0.256, 1.09, 0.0],
                              [(0.0, 0.085 * girth), (1.0, 0.058 * girth)], 12)
        forearm = lathe_segment([sx * 0.256, 1.09, 0.0], [sx * 0.262, 0.82, 0.0],
                                [(0.0, 0.058 * girth), (1.0, 0.047 * girth)], 12)
        hand = lathe_segment([sx * 0.262, 0.82, 0.0], [sx * 0.266, 0.63, 0.015],
                             [(0.0, 0.048 * girth), (1.0, 0.037 * girth)], 10, cap_bottom=True)
        return upper, forearm, hand

    armL_upper, armL_forearm, armL_hand = arm_parts("L")
    armR_upper, armR_forearm, armR_hand = arm_parts("R")

    def leg_parts(side):
        sx = 1.0 if side == "L" else -1.0
        thigh = lathe_segment([sx * 0.105, 0.91, 0.0], [sx * 0.107, 0.51, 0.0],
                              [(0.0, 0.100 * girth), (0.55, 0.083 * girth), (1.0, 0.070 * girth)], 14, cap_bottom=True)
        calf = lathe_segment([sx * 0.107, 0.51, 0.0], [sx * 0.105, 0.13, 0.0],
                             [(0.0, 0.072 * girth), (0.55, 0.066 * girth), (1.0, 0.052 * girth)], 14, cap_bottom=True)
        return thigh, calf

    legL_thigh, legL_calf = leg_parts("L")
    legR_thigh, legR_calf = leg_parts("R")

    belt = lathe_segment([0.0, 0.86, 0.0], [0.0, 1.01, 0.0],
                         [(0.0, 0.190 * girth), (1.0, 0.175 * girth)], 18, cap_bottom=True)

    def boot_part(side):
        sx = 1.0 if side == "L" else -1.0
        return lathe_segment([sx * 0.105, 0.135, 0.0], [sx * 0.105, 0.045, 0.255],
                             [(0.0, 0.064 * girth), (0.6, 0.055 * girth), (1.0, 0.030 * girth)], 12,
                             cap_top=True, cap_bottom=True)

    bootL = boot_part("L")
    bootR = boot_part("R")

    backpack = box_part([0.0, 1.28, -0.128 * girth], [0.105 * girth, 0.135 * girth, 0.078 * girth])
    chest = box_part([0.0, 1.295, 0.150 * girth], [0.082 * girth, 0.080 * girth, 0.030 * girth])
    strap = box_part([0.0, 1.205, 0.172 * girth], [0.088 * girth, 0.022 * girth, 0.028 * girth])
    pouch = box_part([0.118, 0.865, 0.118 * girth], [0.048 * girth, 0.072 * girth, 0.042 * girth])
    visor = lathe_segment([-0.082 * girth, 1.665, 0.080 * girth], [0.082 * girth, 1.665, 0.080 * girth],
                          [(0.0, 0.0), (0.14, 0.046 * girth), (0.86, 0.046 * girth), (1.0, 0.0)], 10)
    kneepad_l = box_part([0.105, 0.52, 0.086 * girth], [0.070 * girth, 0.075 * girth, 0.038 * girth])
    kneepad_r = box_part([-0.105, 0.52, 0.086 * girth], [0.070 * girth, 0.075 * girth, 0.038 * girth])

    shoulder_l = box_part([0.245, 1.41, 0.005], [0.075 * girth, 0.062 * girth, 0.105 * girth])
    shoulder_r = box_part([-0.245, 1.41, 0.005], [0.075 * girth, 0.062 * girth, 0.105 * girth])
    elbow_l = box_part([0.259, 1.115, 0.030 * girth], [0.058 * girth, 0.072 * girth, 0.050 * girth])
    elbow_r = box_part([-0.259, 1.115, 0.030 * girth], [0.058 * girth, 0.072 * girth, 0.050 * girth])

    # ----- skin weights -----
    def slots(pairs):
        joints = [0, 0, 0, 0]
        ws = [0.0, 0.0, 0.0, 0.0]
        s = sum(w for _, w in pairs)
        for k, (j, w) in enumerate(pairs):
            joints[k] = j
            ws[k] = w / s
        return joints, ws

    def weights_uniform(pairs, n_verts):
        joints, ws = slots(pairs)
        return [(joints, ws) for _ in range(n_verts)]

    # weight helpers
    W_TORSO = [(pt("Pelvis"), 0.42), (pt("Spine"), 0.38), (pt("Spine1"), 0.20)]
    W_HEAD = [(pt("Head"), 0.85), (pt("Spine2"), 0.15)]
    W_UPPER_L = [(pt("LUpperArm"), 0.85), (pt("Spine2"), 0.15)]
    W_UPPER_R = [(pt("RUpperArm"), 0.85), (pt("Spine2"), 0.15)]
    W_FORE_L = [(pt("LForearm"), 0.85), (pt("LUpperArm"), 0.15)]
    W_FORE_R = [(pt("RForearm"), 0.85), (pt("RUpperArm"), 0.15)]
    W_HAND_L = [(pt("LHand"), 0.85), (pt("LForearm"), 0.15)]
    W_HAND_R = [(pt("RHand"), 0.85), (pt("RForearm"), 0.15)]
    W_THIGH_L = [(pt("LThigh"), 0.85), (pt("Pelvis"), 0.15)]
    W_THIGH_R = [(pt("RThigh"), 0.85), (pt("Pelvis"), 0.15)]
    W_CALF_L = [(pt("LCalf"), 0.85), (pt("LThigh"), 0.15)]
    W_CALF_R = [(pt("RCalf"), 0.85), (pt("RThigh"), 0.15)]
    W_BOOT_L = [(pt("LFoot"), 0.85), (pt("LCalf"), 0.15)]
    W_BOOT_R = [(pt("RFoot"), 0.85), (pt("RCalf"), 0.15)]
    W_BELT = [(pt("Pelvis"), 0.72), (pt("Spine"), 0.28)]
    W_BP = [(pt("Spine1"), 0.45), (pt("Spine2"), 0.40), (pt("Spine"), 0.15)]
    W_CHEST = [(pt("Spine1"), 0.45), (pt("Spine2"), 0.40), (pt("Spine"), 0.15)]
    W_VISOR = [(pt("Head"), 0.85), (pt("Spine2"), 0.15)]
    W_KNEE = [(pt("LCalf"), 0.55), (pt("LThigh"), 0.45)]
    W_LSH = [(pt("LUpperArm"), 0.55), (pt("Spine2"), 0.45)]
    W_RSH = [(pt("RUpperArm"), 0.55), (pt("Spine2"), 0.45)]
    W_LELE = [(pt("LUpperArm"), 0.45), (pt("LForearm"), 0.55)]
    W_RELE = [(pt("RUpperArm"), 0.45), (pt("RForearm"), 0.55)]
    W_STRAP = [(pt("Spine1"), 0.55), (pt("Spine2"), 0.45)]
    W_POUCH = [(pt("Pelvis"), 0.70), (pt("Spine"), 0.30)]

    def mk_weights(pairs, n):
        return weights_uniform(pairs, n)

    parts = [
        (torso, mk_weights(W_TORSO, len(torso[0])), mat_body),
        (neck, mk_weights(W_TORSO, len(neck[0])), mat_body),
        (head_part, mk_weights(W_HEAD, len(head_part[0])), mat_head),
        (armL_upper, mk_weights(W_UPPER_L, len(armL_upper[0])), mat_body),
        (armL_forearm, mk_weights(W_FORE_L, len(armL_forearm[0])), mat_body),
        (armL_hand, mk_weights(W_HAND_L, len(armL_hand[0])), mat_body),
        (armR_upper, mk_weights(W_UPPER_R, len(armR_upper[0])), mat_body),
        (armR_forearm, mk_weights(W_FORE_R, len(armR_forearm[0])), mat_body),
        (armR_hand, mk_weights(W_HAND_R, len(armR_hand[0])), mat_body),
        (legL_thigh, mk_weights(W_THIGH_L, len(legL_thigh[0])), mat_body),
        (legL_calf, mk_weights(W_CALF_L, len(legL_calf[0])), mat_body),
        (legR_thigh, mk_weights(W_THIGH_R, len(legR_thigh[0])), mat_body),
        (legR_calf, mk_weights(W_CALF_R, len(legR_calf[0])), mat_body),
        (belt, mk_weights(W_BELT, len(belt[0])), mat_gear),
        (bootL, mk_weights(W_BOOT_L, len(bootL[0])), mat_gear),
        (bootR, mk_weights(W_BOOT_R, len(bootR[0])), mat_gear),
        (backpack, mk_weights(W_BP, len(backpack[0])), mat_accent),
        (chest, mk_weights(W_CHEST, len(chest[0])), mat_accent),
        (strap, mk_weights(W_STRAP, len(strap[0])), mat_accent),
        (pouch, mk_weights(W_POUCH, len(pouch[0])), mat_accent),
        (visor, mk_weights(W_VISOR, len(visor[0])), mat_visor),
        (kneepad_l, mk_weights(W_KNEE, len(kneepad_l[0])), mat_accent),
        (kneepad_r, mk_weights(W_KNEE, len(kneepad_r[0])), mat_accent),
        (shoulder_l, mk_weights(W_LSH, len(shoulder_l[0])), mat_gear),
        (shoulder_r, mk_weights(W_RSH, len(shoulder_r[0])), mat_gear),
        (elbow_l, mk_weights(W_LELE, len(elbow_l[0])), mat_gear),
        (elbow_r, mk_weights(W_RELE, len(elbow_r[0])), mat_gear),
    ]

    # merge by material (one primitive per material; 5 materials now)
    by_mat = {}
    for part, weights, mat in parts:
        by_mat.setdefault(mat, []).append((part, weights))

    # build primitives per material (map material index -> prim)
    prims = []
    for mat_id, mat_parts in by_mat.items():
        pos, nrm, uv, idx = [], [], [], []
        joints_bytes = bytearray()
        weights_bytes = bytearray()
        for part, weights in mat_parts:
            ppos, pnrm, puv, pidx = part[0], part[1], part[2], part[3]
            base = len(pos)
            pos.extend(ppos)
            nrm.extend(pnrm)
            uv.extend(puv)
            idx.extend(base + i for i in pidx)
            for (jarr, warr) in weights:
                for jj in jarr:
                    joints_bytes.append(jj)
                weights_bytes += struct.pack("<4f", *warr)
        verts = len(pos)
        pos_acc = B.accessor(b"".join(struct.pack("<3f", *p) for p in pos), 5126, 3, verts, target=ARRAY_BUFFER)
        nrm_acc = B.accessor(b"".join(struct.pack("<3f", *p) for p in nrm), 5126, 3, verts, target=ARRAY_BUFFER)
        uv_acc = B.accessor(b"".join(struct.pack("<2f", *p) for p in uv), 5126, 2, verts, target=ARRAY_BUFFER)
        j_acc = B.accessor(bytes(joints_bytes), 5121, 4, verts, target=ARRAY_BUFFER)
        w_acc = B.accessor(bytes(weights_bytes), 5126, 4, verts, target=ARRAY_BUFFER)
        idx_acc = B.accessor(struct.pack(f"<{len(idx)}H", *idx), 5123, 1, len(idx), target=ELEMENT_ARRAY_BUFFER)
        prims.append({"attributes": {"POSITION": pos_acc, "NORMAL": nrm_acc, "TEXCOORD_0": uv_acc,
                                     "JOINTS_0": j_acc, "WEIGHTS_0": w_acc},
                       "indices": idx_acc, "material": mat_id})

    mesh_id = B.mesh(prims)
    # mesh node already created; set mesh + skin + children of joints
    B.j["nodes"][mesh_node_id]["mesh"] = mesh_id
    B.j["nodes"][mesh_node_id]["skin"] = B.skin([joint_node_ids[i] for i in range(80)], _ibm_bytes(skeleton, ws))

    out = B.finalize([root_node_id])

    # stats
    verts = 0
    tris = 0
    for p in parts:
        verts += len(p[0][0])
        tris += len(p[0][3]) // 3
    mats = [{"name": "body", "size": 512}, {"name": "head", "size": 512},
            {"name": "gear", "size": 256}, {"name": "accent", "size": 256},
            {"name": "visor", "size": 16}]
    return out, {
        "height_m": 1.80,
        "joints": 80,
        "materials": mats,
        "triangles": tris,
        "vertices": verts,
    }


def _ibm_bytes(skeleton, world_rest):
    """Inverse bind matrices (column-major GLTF layout) for each joint."""
    out = bytearray()
    for i, b in enumerate(skeleton):
        wx, wy, wz = world_rest[i]
        # inverse of the rest-global translation matrix (identity rotation):
        # translation (-wx, -wy, -wz). Column-major GLTF MAT4:
        # col0 = [m00, m10, m20, m30] = [1, 0, 0, 0]
        # col1 = [m01, m11, m21, m31] = [0, 1, 0, 0]
        # col2 = [m02, m12, m22, m32] = [0, 0, 1, 0]
        # col3 = [m03, m13, m23, m33] = [-wx, -wy, -wz, 1]
        col0 = [1.0, 0.0, 0.0, 0.0]
        col1 = [0.0, 1.0, 0.0, 0.0]
        col2 = [0.0, 0.0, 1.0, 0.0]
        col3 = [-wx, -wy, -wz, 1.0]
        for col in (col0, col1, col2, col3):
            for x in col:
                out += struct.pack("<f", x)
    return bytes(out)


# ---------------------------------------------------- lantern ------------
def lantern_glb():
    B = GlbBuilder(GEN)
    # 0 = root; 1..n = mesh node
    B.node()
    mesh_node_id = B.node()

    metal_tex = png_rgb(256, 256, tex_scratch(256, 256, seed=31, base=(0.64, 0.66, 0.68), amp=0.12))
    glass_tex = png_rgb(128, 128, tex_noise(128, 128, seed=51, base=(0.95, 0.62, 0.28), amp=0.16))
    metal_black = png_rgb(8, 8, tex_flat(8, 8, (0.0, 0.0, 0.0)))
    white_img = png_rgb(8, 8, tex_flat(8, 8, (1.0, 1.0, 1.0)))

    metal_tex_idx = B.image(metal_tex, "image/png")
    glass_tex_idx = B.image(glass_tex, "image/png")
    metal_black_idx = B.image(metal_black, "image/png")
    white_tex_idx = B.image(white_img, "image/png")

    mat_metal = B.material("metal", [0.55, 0.56, 0.58], metal_tex_idx, metallic=0.72, roughness=0.42,
                           emissive_texture=metal_black_idx, emissive_factor=[0.0, 0.0, 0.0])
    mat_glass = B.material("glass", [0.30, 0.20, 0.12], glass_tex_idx, metallic=0.05, roughness=0.38,
                           emissive_texture=white_tex_idx, emissive_factor=[2.6, 1.6, 0.5])

    # pole (at model origin, +Y): flared base then straight to 25.85
    pole = lathe_segment([0.0, 0.0, 0.0], [0.0, 25.85, 0.0],
                         [(0.0, 0.30), (0.03, 0.16), (0.07, 0.135), (0.52, 0.088),
                          (0.97, 0.070), (1.0, 0.060)], 16, cap_bottom=True)
    finial_top = lathe_segment([0.0, 25.85, 0.0], [0.0, 26.28, 0.0],
                               [(0.0, 0.060), (0.55, 0.088), (1.0, 0.0)], 12)
    collar = lathe_segment([0.0, 22.55, 0.0], [0.0, 22.95, 0.0],
                           [(0.0, 0.125), (1.0, 0.125)], 16, cap_bottom=True)
    collar2 = lathe_segment([0.0, 21.28, 0.0], [0.0, 21.55, 0.0],
                            [(0.0, 0.104), (1.0, 0.104)], 16, cap_bottom=True)

    arm = lathe_segment([0.0, 24.85, 0.0], [9.55, 24.85, 0.0],
                        [(0.0, 0.062), (0.45, 0.055), (1.0, 0.062)], 12)
    finial_arm = lathe_segment([9.55, 24.85, 0.0], [9.55, 25.18, 0.0],
                               [(0.0, 0.062), (1.0, 0.0)], 10)
    arm_collar = lathe_segment([9.55, 24.38, 0.0], [9.55, 24.85, 0.0],
                               [(0.0, 0.088), (1.0, 0.062)], 12, cap_bottom=True)

    chain = lathe_segment([9.55, 19.62, 0.0], [9.55, 24.85, 0.0],
                          [(0.0, 0.022), (1.0, 0.022)], 8)

    cap = lathe_segment([9.55, 18.98, 0.0], [9.55, 19.42, 0.0],
                        [(0.0, 0.34), (0.55, 0.115), (0.85, 0.082), (1.0, 0.062)], 18, cap_top=True)
    cap_finial = lathe_segment([9.55, 19.42, 0.0], [9.55, 19.62, 0.0],
                               [(0.0, 0.062), (1.0, 0.0)], 10)

    bottom_cap = lathe_segment([9.55, 17.10, 0.0], [9.55, 17.35, 0.0],
                               [(0.0, 0.05), (1.0, 0.30)], 18, cap_bottom=True)
    bottom_tip = lathe_segment([9.55, 16.72, 0.0], [9.55, 17.10, 0.0],
                               [(0.0, 0.0), (1.0, 0.05)], 10)

    metal_parts = [pole, finial_top, collar, collar2, arm, finial_arm, arm_collar,
                   chain, cap, cap_finial, bottom_cap, bottom_tip]

    glass = lathe_segment([9.55, 17.35, 0.0], [9.55, 18.98, 0.0],
                          [(0.0, 0.30), (0.45, 0.44), (1.0, 0.32)], 24)

    def make_prim_unweighted(pos, nrm, uv, idx, mat_id, joints=None):
        verts = len(pos)
        pos_acc = B.accessor(b"".join(struct.pack("<3f", *p) for p in pos), 5126, 3, verts, target=ARRAY_BUFFER)
        nrm_acc = B.accessor(b"".join(struct.pack("<3f", *p) for p in nrm), 5126, 3, verts, target=ARRAY_BUFFER)
        uv_acc = B.accessor(b"".join(struct.pack("<2f", *p) for p in uv), 5126, 2, verts, target=ARRAY_BUFFER)
        idx_acc = B.accessor(struct.pack(f"<{len(idx)}H", *idx), 5123, 1, len(idx), target=ELEMENT_ARRAY_BUFFER)
        return {"attributes": {"POSITION": pos_acc, "NORMAL": nrm_acc, "TEXCOORD_0": uv_acc},
                "indices": idx_acc, "material": mat_id}

    def merge_geom(parts):
        pos, nrm, uv, idx = [], [], [], []
        for p in parts:
            base = len(pos)
            pos.extend(p[0])
            nrm.extend(p[1])
            uv.extend(p[2])
            idx.extend(base + x for x in p[3])
        return pos, nrm, uv, idx

    # metal primitive (no skin)
    metal_pos, metal_nrm, metal_uv, metal_idx = merge_geom(metal_parts)
    metal_prim = make_prim_unweighted(metal_pos, metal_nrm, metal_uv, metal_idx, mat_metal)
    # glass primitive
    glass_prim = make_prim_unweighted(glass[0], glass[1], glass[2], glass[3], mat_glass)

    mesh_id = B.mesh([metal_prim, glass_prim])
    B.j["nodes"][mesh_node_id] = {"mesh": mesh_id}
    B.j["nodes"][0] = {"children": [mesh_node_id]}

    out = B.finalize([mesh_node_id])

    tris = sum(len(p[3]) // 3 for p in metal_parts + [glass])
    verts = sum(len(p[0]) for p in metal_parts + [glass])
    return out, {"images": len(B.j["images"]), "meshes": len(B.j["meshes"]),
                "triangles": tris, "vertices": verts, "height_m": 26.28}


# ---------------------------------------------------------- main ----------
def main():
    print("build_placeholders: original CC0-1.0 placeholder art")

    os.makedirs(os.path.join(ART, "characters"), exist_ok=True)
    os.makedirs(os.path.join(ART, "props"), exist_ok=True)
    os.makedirs(os.path.join(ART, "env"), exist_ok=True)
    os.makedirs(os.path.dirname(LIC_EVIDENCE), exist_ok=True)

    lic_text = """LICENSE (placeholder art)
====================

The artwork in this repository (content/art/*) was generated by
tools/assets/build_placeholders.py as ORIGINAL artwork created for this
project. It is not derived from, nor is it a copy or modification of,
any third-party work.

It is dedicated to the public domain under Creative Commons CC0 1.0
Universal (https://creativecommons.org/publicdomain/zero/1.0/).

You are free to use, modify, remix, sell and redistribute it with or
without attribution, without any warranty.
"""
    with open(LIC_EVIDENCE, "w", encoding="utf-8") as fh:
        fh.write(lic_text)
    ev_sha = hashlib.sha256(open(LIC_EVIDENCE, "rb").read()).hexdigest()

    outputs = {}  # rel -> bytes

    # ---- characters ----
    characters = {
        "kira": dict(id="kira", body=(0.08, 0.09, 0.11), head=(0.12, 0.13, 0.12),
                     gear=(0.06, 0.075, 0.070), accent=(0.20, 0.80, 0.42), girth=0.88),
        "grid_police": dict(id="grid_police", body=(0.135, 0.145, 0.105), head=(0.10, 0.10, 0.095),
                            gear=(0.075, 0.085, 0.070), accent=(0.72, 0.22, 0.16), girth=1.0),
        "grid_atu": dict(id="grid_atu", body=(0.085, 0.135, 0.115), head=(0.09, 0.09, 0.085),
                         gear=(0.070, 0.090, 0.075), accent=(0.22, 0.55, 0.38), girth=0.98),
    }
    reports = {}
    for cid, spec in characters.items():
        glb, report = character_glb(spec)
        rel = f"content/art/characters/{cid}.glb"
        with open(os.path.join(ROOT, rel), "wb") as fh:
            fh.write(glb)
        outputs[rel] = glb
        reports[rel] = report

    # ---- lantern ----
    lantern_bytes, lantern_report = lantern_glb()
    rel = "content/art/props/lantern.glb"
    with open(os.path.join(ROOT, rel), "wb") as fh:
        fh.write(lantern_bytes)
    outputs[rel] = lantern_bytes
    reports[rel] = lantern_report

    # ---- HDRI ----
    hdr = hdr_encode(env_pixels(1024, 512), 1024, 512)
    rel = "content/art/env/rainline_night_1k.hdr"
    with open(os.path.join(ROOT, rel), "wb") as fh:
        fh.write(hdr)
    outputs[rel] = hdr
    reports[rel] = {"dims": "-Y 512 +X 1024"}

    # ---- rewrite art.lock.json ----
    manifest = json.load(open(MANIFEST, "r", encoding="utf-8"))
    lock_outputs = {}
    for rel, data in outputs.items():
        m_id = next((a["id"] for a in manifest["assets"] if a["out"] == rel), None)
        lock_outputs[rel] = {
            "asset": m_id if m_id else "UNKNOWN",
            "bytes": len(data),
            "license": "CC0-1.0",
            "report": reports[rel],
            "sha256": hashlib.sha256(data).hexdigest(),
        }
    with open(LOCK, "w", encoding="utf-8") as fh:
        json.dump({"outputs": lock_outputs}, fh, indent=4)

    # ---- update manifest ----
    # lore-fit rename: the HDRI is the Rainline night alley, not Potsdamer Platz
    for a in manifest["assets"]:
        if a.get("out", "").endswith("potsdamer_platz_1k.hdr"):
            a["id"] = "hdri_rainline_night"
            a["out"] = "content/art/env/rainline_night_1k.hdr"
            a["role"] = "night rain-alley image-based lighting + wet-street reflections (dimmed for night)"
    for a in manifest["assets"]:
        a["license"] = "CC0-1.0"
        a["source"] = "original placeholder art created for this project (no external source)"
        a["copyright"] = "JCS Technologies"
        a["license_url"] = "https://creativecommons.org/publicdomain/zero/1.0/"
        a["license_evidence"] = {
            "file": "docs/licenses/placeholder-art-CC0.txt",
            "url": "https://creativecommons.org/publicdomain/zero/1.0/",
            "must_contain": ["CC0", "creativecommons.org/publicdomain/zero"],
            "sha256": ev_sha,
        }
        a["note"] = "original placeholder artwork (CC0-1.0) generated by tools/assets/build_placeholders.py - swap with final art before release"
        for key in ("base", "files", "use", "max_texture", "textures", "paint_out"):
            a.pop(key, None)
    manifest["comment"] = ("Every file GRIDFALL ships. tools/assets/build_placeholders.py generates the placeholder art; "
                          "tools/ci/check_assets.py checks content/art against this file and docs/THIRD_PARTY.md.")
    with open(MANIFEST, "w", encoding="utf-8") as fh:
        json.dump(manifest, fh, indent=4)

    # ---- THIRD_PARTY.md ----
    # The art table + evidence lives ONLY in this section; the rest of the doc
    # (runtime notices, test framework, etc.) is left untouched so the pack
    # keeps its runtime-credits lineage.
    art_rows = []
    for a in manifest["assets"]:
        holder = a["copyright"].split(";")[0].strip()
        art_rows.append(f"| `{a['out']}` | {a.get('role', '')} | {a['source']} | {a['license']} | {holder} |")
    art_block = (
        "| File | Role | Source | License | Holder |\n"
        "|---|---|---|---|---|\n"
        + "\n".join(art_rows) + "\n\n"
        "Licence evidence: `docs/licenses/placeholder-art-CC0.txt`\n"
        "(CC0-1.0 - see `tools/assets/manifest.json`).\n"
    )
    if os.path.exists(TP):
        existing = open(TP, "r", encoding="utf-8").read()
        lines = existing.splitlines()
        i = 0
        start = None
        for idx, ln in enumerate(lines):
            if ln.strip() == "| File | Role | Source | License | Holder |":
                start = idx
                break
        end = None
        if start is not None:
            end = None
            for idx in range(start, len(lines)):
                if lines[idx].startswith("Licence evidence:"):
                    # the evidence line plus the following "(CC0-1.0" line
                    end = idx + 1
                    if end < len(lines) and lines[end].lstrip().startswith("(CC0-1.0"):
                        end += 1
                    break
        if start is not None and end is not None and end > start:
            new_doc = "\n".join(lines[:start]) + "\n" + art_block + "\n" + "\n".join(lines[end:])
            with open(TP, "w", encoding="utf-8") as fh:
                fh.write(new_doc)
            print("THIRD_PARTY.md: art table refreshed, runtime/test sections preserved")
        else:
            # no art table found - write the whole doc (original behavior)
            lines = [
                "# Third-Party Notices", "",
                "GRIDFALL ships original placeholder art, all dedicated to the public domain under Creative Commons CC0-1.0.",
                "It was generated by `tools/assets/build_placeholders.py` and is not derived from any third-party work.",
                "",
                art_block,
            ]
            with open(TP, "w", encoding="utf-8") as fh:
                fh.write("\n".join(lines))
    else:
        lines = [
            "# Third-Party Notices", "",
            "GRIDFALL ships original placeholder art, all dedicated to the public domain under Creative Commons CC0-1.0.",
            "It was generated by `tools/assets/build_placeholders.py` and is not derived from any third-party work.",
            "",
            art_block,
        ]
        with open(TP, "w", encoding="utf-8") as fh:
            fh.write("\n".join(lines))

    print("wrote placeholder art + lock + manifest + THIRD_PARTY.md")
    for rel, ent in lock_outputs.items():
        print(f"  {rel}  {ent['bytes']} bytes")

    # ---- report summary ----
    tot = sum(len(d) for d in outputs.values())
    print(f"  total {tot} bytes, {len(outputs)} files")


if __name__ == "__main__":
    main()
