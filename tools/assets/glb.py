"""Minimal glTF 2.0 binary (.glb) writer and reader for the GRIDFALL asset pipeline.

Written from the Khronos glTF 2.0 specification. Only what the pipeline emits
is supported: float/uint accessors, one buffer, embedded images.

Copyright Julian Cassius Subban / JCS Technologies.
"""

from __future__ import annotations

import json
import math
import struct

import numpy as np

FLOAT, UBYTE, USHORT, UINT = 5126, 5121, 5123, 5125
_COMP = {np.dtype("float32"): FLOAT, np.dtype("uint8"): UBYTE, np.dtype("uint16"): USHORT, np.dtype("uint32"): UINT}
_TYPE = {1: "SCALAR", 2: "VEC2", 3: "VEC3", 4: "VEC4", 16: "MAT4"}
ARRAY_BUFFER, ELEMENT_ARRAY_BUFFER = 34962, 34963


class GlbWriter:
    def __init__(self, generator, copyright_=None):
        self.j = {"asset": {"version": "2.0", "generator": generator}, "scene": 0, "scenes": [{"nodes": []}],
                  "nodes": [], "meshes": [], "accessors": [], "bufferViews": [], "buffers": [],
                  "materials": [], "textures": [], "images": [], "samplers": [], "skins": []}
        if copyright_:
            self.j["asset"]["copyright"] = copyright_
        self.bin = bytearray()

    def _view(self, data: bytes, target=None):
        while len(self.bin) % 4:
            self.bin.append(0)
        v = {"buffer": 0, "byteOffset": len(self.bin), "byteLength": len(data)}
        if target:
            v["target"] = target
        self.bin += data
        self.j["bufferViews"].append(v)
        return len(self.j["bufferViews"]) - 1

    def accessor(self, arr: np.ndarray, kind=None, target=ARRAY_BUFFER, minmax=False, normalized=False):
        arr = np.ascontiguousarray(arr)
        ncomp = 1 if arr.ndim == 1 else arr.shape[1]
        a = {"bufferView": self._view(arr.tobytes(), target), "componentType": _COMP[arr.dtype],
             "count": int(arr.shape[0]), "type": kind or _TYPE[ncomp]}
        if normalized:
            a["normalized"] = True
        if minmax:
            a["min"] = [float(x) for x in np.atleast_1d(arr.min(axis=0))]
            a["max"] = [float(x) for x in np.atleast_1d(arr.max(axis=0))]
        self.j["accessors"].append(a)
        return len(self.j["accessors"]) - 1

    def image(self, data: bytes, mime, name=None):
        img = {"bufferView": self._view(data), "mimeType": mime}
        if name:
            img["name"] = name
        self.j["images"].append(img)
        if not self.j["samplers"]:
            self.j["samplers"].append({"magFilter": 9729, "minFilter": 9987, "wrapS": 10497, "wrapT": 10497})
        self.j["textures"].append({"source": len(self.j["images"]) - 1, "sampler": 0})
        return len(self.j["textures"]) - 1

    def node(self, **kw):
        self.j["nodes"].append({k: v for k, v in kw.items() if v is not None})
        return len(self.j["nodes"]) - 1

    def to_bytes(self):
        j = {k: v for k, v in self.j.items() if v != [] or k in ("scenes", "nodes")}
        while len(self.bin) % 4:
            self.bin.append(0)
        j["buffers"] = [{"byteLength": len(self.bin)}]
        js = json.dumps(j, separators=(",", ":")).encode()
        while len(js) % 4:
            js += b" "
        total = 12 + 8 + len(js) + 8 + len(self.bin)
        out = bytearray(struct.pack("<III", 0x46546C67, 2, total))
        out += struct.pack("<II", len(js), 0x4E4F534A) + js
        out += struct.pack("<II", len(self.bin), 0x004E4942) + self.bin
        return bytes(out)


def read_glb(data: bytes):
    magic, ver, total = struct.unpack_from("<III", data, 0)
    if magic != 0x46546C67 or ver != 2 or total != len(data):
        raise ValueError("not a glTF 2.0 binary")
    off, j, binchunk = 12, None, b""
    while off < len(data):
        n, kind = struct.unpack_from("<II", data, off)
        chunk = data[off + 8:off + 8 + n]
        if kind == 0x4E4F534A:
            j = json.loads(chunk)
        elif kind == 0x004E4942:
            binchunk = chunk
        off += 8 + n
    return j, binchunk


def accessor_array(j, binchunk, idx):
    a = j["accessors"][idx]
    v = j["bufferViews"][a["bufferView"]]
    dt = {FLOAT: np.float32, UBYTE: np.uint8, USHORT: np.uint16, UINT: np.uint32}[a["componentType"]]
    n = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a["type"]]
    start = v.get("byteOffset", 0) + a.get("byteOffset", 0)
    end = start + a["count"] * n * np.dtype(dt).itemsize
    if end > v.get("byteOffset", 0) + v["byteLength"] or end > len(binchunk):
        raise ValueError(f"accessor {idx} runs past its buffer view")
    arr = np.frombuffer(binchunk[start:end], dtype=dt)
    return arr.reshape(a["count"], n) if n > 1 else arr


def mat_to_trs(m):
    """Row-major 4x4 (column-vector convention) -> (t, quat xyzw, s)."""
    m = np.asarray(m, dtype=np.float64)
    t = m[:3, 3].copy()
    s = np.linalg.norm(m[:3, :3], axis=0)
    r = m[:3, :3] / s
    if np.linalg.det(r) < 0:
        s[0] = -s[0]
        r[:, 0] = -r[:, 0]
    # rotation -> quaternion (Shepperd 1978): of 4w^2 = 1 + tr and
    # 4x_a^2 = 1 + 2 r_aa - tr, take the largest for the square root (it is at
    # least 1/4, so nothing cancels) and get the other three from sums and
    # differences of the off-diagonal pair that involves it
    tr = float(np.trace(r))
    big = int(np.argmax([tr, r[0, 0], r[1, 1], r[2, 2]]))
    q = np.zeros(4)                                    # x, y, z, w
    if big == 0:
        q[3] = 0.5 * math.sqrt(max(1.0 + tr, 0.0))
        inv4 = 0.25 / q[3]
        for a in range(3):
            b, c = (a + 1) % 3, (a + 2) % 3
            q[a] = (r[c, b] - r[b, c]) * inv4
    else:
        a = big - 1
        b, c = (a + 1) % 3, (a + 2) % 3
        q[a] = 0.5 * math.sqrt(max(1.0 + 2.0 * r[a, a] - tr, 0.0))
        inv4 = 0.25 / q[a]
        q[b] = (r[a, b] + r[b, a]) * inv4
        q[c] = (r[a, c] + r[c, a]) * inv4
        q[3] = (r[c, b] - r[b, c]) * inv4
    q /= np.linalg.norm(q)
    if q[3] < 0:
        q = -q
    return t, q, s


def trs_to_mat(t, q, s):
    x, y, z, w = q
    r = np.array([[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
                  [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
                  [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]])
    m = np.eye(4)
    m[:3, :3] = r * np.asarray(s)
    m[:3, 3] = t
    return m
