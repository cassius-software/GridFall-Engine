"""Clean-room reader for binary FBX (7.x) files.

Written for GRIDFALL from the publicly documented binary layout (node records
with typed property lists, zlib-compressed arrays, OO/OP connections). It reads
what the asset pipeline needs - meshes, the bone hierarchy, skin clusters, bind
poses, materials and texture file names - and nothing else. No code from any
other FBX importer was used.

Copyright Julian Cassius Subban / JCS Technologies.
"""

from __future__ import annotations

import math
import struct
import zlib
from dataclasses import dataclass, field

MAGIC = b"Kaydara FBX Binary  \x00"


@dataclass
class Node:
    name: str
    props: list
    children: list = field(default_factory=list)

    def find(self, name):
        for c in self.children:
            if c.name == name:
                return c
        return None

    def find_all(self, name):
        return [c for c in self.children if c.name == name]

    def value(self, name, default=None):
        c = self.find(name)
        return c.props[0] if c is not None and c.props else default


class FbxError(ValueError):
    pass


def _read_props(buf, off, count):
    out = []
    for _ in range(count):
        t = chr(buf[off]); off += 1
        if t == "Y":
            out.append(struct.unpack_from("<h", buf, off)[0]); off += 2
        elif t == "C":
            out.append(bool(buf[off])); off += 1
        elif t == "I":
            out.append(struct.unpack_from("<i", buf, off)[0]); off += 4
        elif t == "F":
            out.append(struct.unpack_from("<f", buf, off)[0]); off += 4
        elif t == "D":
            out.append(struct.unpack_from("<d", buf, off)[0]); off += 8
        elif t == "L":
            out.append(struct.unpack_from("<q", buf, off)[0]); off += 8
        elif t in "fdlib":
            n, enc, clen = struct.unpack_from("<III", buf, off); off += 12
            raw = bytes(buf[off:off + clen]); off += clen
            if enc == 1:
                raw = zlib.decompress(raw)
            elif enc != 0:
                raise FbxError(f"unknown array encoding {enc}")
            fmt = {"f": "f", "d": "d", "l": "q", "i": "i", "b": "B"}[t]
            size = struct.calcsize(fmt)
            if len(raw) != n * size:
                raise FbxError(f"array length mismatch ({len(raw)} != {n}*{size})")
            out.append(list(struct.unpack(f"<{n}{fmt}", raw)))
        elif t in "SR":
            n = struct.unpack_from("<I", buf, off)[0]; off += 4
            raw = bytes(buf[off:off + n]); off += n
            out.append(raw.decode("utf-8", "replace") if t == "S" else raw)
        else:
            raise FbxError(f"unknown property type {t!r} at {off - 1}")
    return out, off


def _read_node(buf, off, wide):
    if wide:
        end, nprops, plen = struct.unpack_from("<QQQ", buf, off); off += 24
    else:
        end, nprops, plen = struct.unpack_from("<III", buf, off); off += 12
    nlen = buf[off]; off += 1
    if end == 0:
        return None, off
    name = bytes(buf[off:off + nlen]).decode("ascii", "replace"); off += nlen
    props, p_end = _read_props(buf, off, nprops)
    if p_end != off + plen:
        raise FbxError(f"property list size mismatch in {name}")
    off = p_end
    node = Node(name, props)
    null_len = 25 if wide else 13
    while off < end:
        if end - off == null_len and not any(buf[off:end]):
            off = end
            break
        child, off = _read_node(buf, off, wide)
        if child is None:
            break
        node.children.append(child)
    return node, end


def parse(data: bytes):
    if not data.startswith(MAGIC):
        raise FbxError("not a binary FBX file")
    version = struct.unpack_from("<I", data, 23)[0]
    wide = version >= 7500
    off = 27
    top = []
    while off < len(data):
        node, off = _read_node(data, off, wide)
        if node is None:
            break
        top.append(node)
    return version, Node("<root>", [], top)


# ---------------------------------------------------------------------------
#  scene interpretation
# ---------------------------------------------------------------------------

def split_name(s):
    """'Name\\x00\\x01Class' -> ('Name', 'Class')."""
    if "\x00\x01" in s:
        a, b = s.split("\x00\x01", 1)
        return a, b
    return s, ""


def props70(node):
    out = {}
    p70 = node.find("Properties70")
    if p70 is None:
        return out
    for p in p70.find_all("P"):
        if not p.props:
            continue
        out[p.props[0]] = p.props[4:] if len(p.props) > 4 else []
    return out


# 4x4 matrices are row-major nested lists, applied to column vectors (M @ v).
def mat_identity():
    return [[1.0 if i == j else 0.0 for j in range(4)] for i in range(4)]


def mat_mul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]


def mat_from_fbx(arr16):
    # FBX stores matrices column-major (translation in elements 12..14)
    return [[arr16[c * 4 + r] for c in range(4)] for r in range(4)]


def mat_translate(t):
    m = mat_identity()
    m[0][3], m[1][3], m[2][3] = t
    return m


def mat_scale(s):
    m = mat_identity()
    m[0][0], m[1][1], m[2][2] = s
    return m


def _rx(a):
    c, s = math.cos(a), math.sin(a)
    return [[1, 0, 0, 0], [0, c, -s, 0], [0, s, c, 0], [0, 0, 0, 1]]


def _ry(a):
    c, s = math.cos(a), math.sin(a)
    return [[c, 0, s, 0], [0, 1, 0, 0], [-s, 0, c, 0], [0, 0, 0, 1]]


def _rz(a):
    c, s = math.cos(a), math.sin(a)
    return [[c, -s, 0, 0], [s, c, 0, 0], [0, 0, 1, 0], [0, 0, 0, 1]]


# FBX EulerOrder enum: 0 XYZ, 1 XZY, 2 YZX, 3 YXZ, 4 ZXY, 5 ZYX. "XYZ" means X is
# applied first, so the matrix is Rz * Ry * Rx.
_ORDERS = {0: "XYZ", 1: "XZY", 2: "YZX", 3: "YXZ", 4: "ZXY", 5: "ZYX"}


def mat_euler(deg, order=0):
    rad = [math.radians(v) for v in deg]
    fn = {"X": _rx(rad[0]), "Y": _ry(rad[1]), "Z": _rz(rad[2])}
    m = mat_identity()
    for axis in _ORDERS.get(order, "XYZ"):
        m = mat_mul(fn[axis], m)
    return m


def mat_inverse(m):
    # general 4x4 inverse by Gauss-Jordan elimination
    a = [row[:] + [1.0 if i == j else 0.0 for j in range(4)] for i, row in enumerate(m)]
    for col in range(4):
        piv = max(range(col, 4), key=lambda r: abs(a[r][col]))
        if abs(a[piv][col]) < 1e-12:
            raise FbxError("singular matrix")
        a[col], a[piv] = a[piv], a[col]
        p = a[col][col]
        a[col] = [v / p for v in a[col]]
        for r in range(4):
            if r != col:
                f = a[r][col]
                if f:
                    a[r] = [x - f * y for x, y in zip(a[r], a[col])]
    return [row[4:] for row in a]


def mat_apply(m, v, w=1.0):
    return [m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2] + m[i][3] * w for i in range(3)]


def local_matrix(p):
    """FBX node transform: T * Roff * Rp * Rpre * R * Rpost^-1 * Rp^-1 * Soff * Sp * S * Sp^-1."""
    def v3(key, d=(0.0, 0.0, 0.0)):
        x = p.get(key)
        return [float(x[0]), float(x[1]), float(x[2])] if x and len(x) >= 3 else list(d)
    order = int(p["RotationOrder"][0]) if p.get("RotationOrder") else 0
    T = mat_translate(v3("Lcl Translation"))
    R = mat_euler(v3("Lcl Rotation"), order)
    S = mat_scale(v3("Lcl Scaling", (1.0, 1.0, 1.0)))
    Rpre = mat_euler(v3("PreRotation"), 0)
    Rpost = mat_euler(v3("PostRotation"), 0)
    Roff = mat_translate(v3("RotationOffset"))
    Rp = mat_translate(v3("RotationPivot"))
    Soff = mat_translate(v3("ScalingOffset"))
    Sp = mat_translate(v3("ScalingPivot"))
    m = T
    for x in (Roff, Rp, Rpre, R, mat_inverse(Rpost), mat_inverse(Rp), Soff, Sp, S, mat_inverse(Sp)):
        m = mat_mul(m, x)
    return m


def geometric_matrix(p):
    def v3(key, d=(0.0, 0.0, 0.0)):
        x = p.get(key)
        return [float(x[0]), float(x[1]), float(x[2])] if x and len(x) >= 3 else list(d)
    return mat_mul(mat_mul(mat_translate(v3("GeometricTranslation")), mat_euler(v3("GeometricRotation"))),
                   mat_scale(v3("GeometricScaling", (1.0, 1.0, 1.0))))


@dataclass
class Scene:
    version: int
    objects: dict          # id -> Node
    names: dict            # id -> (name, class, subtype)
    children: dict         # parent id -> [child ids] (OO)
    parents: dict          # child id -> [parent ids] (OO)
    prop_links: list       # (child, parent, property) (OP)
    settings: dict

    def kind(self, oid):
        return self.objects[oid].name

    def of_kind(self, kind, subtype=None):
        return [i for i, n in self.objects.items()
                if n.name == kind and (subtype is None or self.names[i][2] == subtype)]

    def model_parent(self, oid):
        for p in self.parents.get(oid, []):
            if p != 0 and p in self.objects and self.objects[p].name == "Model":
                return p
        return None

    def global_matrix(self, oid, _cache=None):
        cache = _cache if _cache is not None else {}
        if oid in cache:
            return cache[oid]
        m = local_matrix(props70(self.objects[oid]))
        par = self.model_parent(oid)
        if par is not None:
            m = mat_mul(self.global_matrix(par, cache), m)
        cache[oid] = m
        return m


def load(data: bytes) -> Scene:
    version, root = parse(data)
    objs_node = root.find("Objects")
    conns_node = root.find("Connections")
    if objs_node is None or conns_node is None:
        raise FbxError("missing Objects or Connections")
    objects, names = {}, {}
    for n in objs_node.children:
        if not n.props:
            continue
        oid = n.props[0]
        objects[oid] = n
        nm, cls = split_name(n.props[1]) if len(n.props) > 1 and isinstance(n.props[1], str) else ("", "")
        sub = n.props[2] if len(n.props) > 2 and isinstance(n.props[2], str) else ""
        names[oid] = (nm, cls, sub)
    children, parents, prop_links = {}, {}, []
    for c in conns_node.find_all("C"):
        kind, a, b = c.props[0], c.props[1], c.props[2]
        if kind == "OO":
            children.setdefault(b, []).append(a)
            parents.setdefault(a, []).append(b)
        elif kind == "OP":
            prop_links.append((a, b, c.props[3] if len(c.props) > 3 else ""))
    gs = root.find("GlobalSettings")
    settings = props70(gs) if gs is not None else {}
    return Scene(version, objects, names, children, parents, prop_links, settings)


@dataclass
class MeshData:
    name: str
    model_id: int
    positions: list        # control points, mesh-local
    polygons: list         # list of lists of control-point indices
    normals: list | None   # per polygon-vertex (flattened in polygon order)
    uvs: list | None       # per polygon-vertex
    materials: list        # per polygon material slot
    geo_matrix: list       # node global * geometric


def _layer(geom, name, values_key, index_key, npv, cp_index, poly_index):
    """Expands a LayerElement to one value per polygon-vertex."""
    le = geom.find(name)
    if le is None:
        return None
    mapping = le.value("MappingInformationType", "ByPolygonVertex")
    ref = le.value("ReferenceInformationType", "Direct")
    vals = le.value(values_key)
    if vals is None:
        return None
    stride = 2 if name == "LayerElementUV" else 3
    idx = le.value(index_key) if ref in ("IndexToDirect", "Index") else None
    out = []
    for k in range(npv):
        if mapping in ("ByPolygonVertex",):
            j = idx[k] if idx is not None else k
        elif mapping in ("ByVertice", "ByVertex", "ByControlPoint"):
            j = idx[cp_index[k]] if idx is not None else cp_index[k]
        elif mapping == "ByPolygon":
            j = idx[poly_index[k]] if idx is not None else poly_index[k]
        elif mapping == "AllSame":
            j = idx[0] if idx is not None else 0
        else:
            raise FbxError(f"unsupported mapping {mapping}")
        out.append(tuple(vals[j * stride:(j + 1) * stride]))
    return out


def meshes(scene: Scene):
    out = []
    cache = {}
    for gid in scene.of_kind("Geometry", "Mesh"):
        geom = scene.objects[gid]
        verts = geom.value("Vertices")
        pvi = geom.value("PolygonVertexIndex")
        if not verts or not pvi:
            continue
        model = next((p for p in scene.parents.get(gid, []) if p in scene.objects
                      and scene.objects[p].name == "Model"), None)
        if model is None:
            continue
        positions = [tuple(verts[i:i + 3]) for i in range(0, len(verts), 3)]
        polys, cur, cp_index, poly_index = [], [], [], []
        for v in pvi:
            if v < 0:
                cur.append(-v - 1)
                polys.append(cur)
                cur = []
            else:
                cur.append(v)
        for pi, poly in enumerate(polys):
            for v in poly:
                cp_index.append(v)
                poly_index.append(pi)
        npv = len(cp_index)
        normals = _layer(geom, "LayerElementNormal", "Normals", "NormalsIndex", npv, cp_index, poly_index)
        uvs = _layer(geom, "LayerElementUV", "UV", "UVIndex", npv, cp_index, poly_index)
        mats = [0] * len(polys)
        lem = geom.find("LayerElementMaterial")
        if lem is not None:
            m = lem.value("Materials") or [0]
            if lem.value("MappingInformationType", "AllSame") == "AllSame":
                mats = [m[0]] * len(polys)
            else:
                mats = list(m[:len(polys)])
        gm = mat_mul(scene.global_matrix(model, cache), geometric_matrix(props70(scene.objects[model])))
        out.append(MeshData(scene.names[model][0], model, positions, polys, normals, uvs, mats, gm))
    return out


def model_materials(scene: Scene, model_id):
    """Material ids connected to a model, in connection order (= the material slot index)."""
    return [c for c in scene.children.get(model_id, [])
            if c in scene.objects and scene.objects[c].name == "Material"]


def material_textures(scene: Scene, mat_id):
    """{property: file name} for textures linked to a material."""
    out = {}
    for child, parent, prop in scene.prop_links:
        if parent == mat_id and child in scene.objects and scene.objects[child].name == "Texture":
            t = scene.objects[child]
            fn = t.value("RelativeFilename") or t.value("FileName") or ""
            out[prop] = fn.replace("\\", "/").split("/")[-1]
    return out


@dataclass
class Skin:
    mesh_model: int
    clusters: list         # (bone model id, indices, weights, transform, transform_link)


def skins(scene: Scene):
    out = []
    for sid in scene.of_kind("Deformer", "Skin"):
        geo = next((p for p in scene.parents.get(sid, []) if p in scene.objects
                    and scene.objects[p].name == "Geometry"), None)
        if geo is None:
            continue
        model = next((p for p in scene.parents.get(geo, []) if p in scene.objects
                      and scene.objects[p].name == "Model"), None)
        clusters = []
        for cid in scene.children.get(sid, []):
            c = scene.objects.get(cid)
            if c is None or c.name != "Deformer" or scene.names[cid][2] != "Cluster":
                continue
            bone = next((x for x in scene.children.get(cid, []) if x in scene.objects
                         and scene.objects[x].name == "Model"), None)
            idx = c.value("Indexes") or []
            w = c.value("Weights") or []
            tr = c.value("Transform")
            tl = c.value("TransformLink")
            if bone is None or tr is None or tl is None:
                continue
            clusters.append((bone, idx, w, mat_from_fbx(tr), mat_from_fbx(tl)))
        out.append(Skin(model, clusters))
    return out
