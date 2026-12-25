#!/usr/bin/env python3
"""tools/levels/planview.py - a top-down plan of a mission YAML, as a PNG (needs Pillow).

    python3 tools/levels/planview.py content/missions/m2_alley_trap_phoenix.yaml out.png [--px 8]
        [--floor Y | --all] [--nav] [--paths build/m2_paths.json] [--route tests/m2_route.hpp]

Boxes are drawn lowest first, shaded by height and tinted by material; studio-only boxes are
outlined; destructible/structural members are red, lights yellow, glass cyan. Agents are dots with
their patrol lines, volumes are circles, intel files are stars, vehicles are their real footprints,
the spawn is a green arrow. Only one storey is drawn: boxes whose bottom is below Y + 2.6 m and whose
top is above Y, with Y = 0 unless --floor Y is given (--all draws every box, roofs included). --nav
outlines the cells the C++ AI can walk (missionkit.NavGrid): the main island green, every other island
its own colour (an agent on another island cannot reach Kira, and re-plans every tick trying). --paths/--route overlay a studio bot path or a C++ route.

Clean-room: written from scratch for this engine.
"""
from __future__ import annotations

import json
import math
import re
import sys

try:
    from PIL import Image, ImageDraw
except ImportError:  # pragma: no cover
    sys.exit("planview: needs Pillow (pip install pillow)")
import yaml

MAT = {"glass": (120, 200, 220), "drywall": (200, 196, 186), "concrete": (150, 150, 150),
       "steel": (110, 125, 140), "bedrock": (60, 60, 60)}
DIMS = {"interceptor": (4.95, 1.98), "apc": (6.95, 2.72), "tank": (9.8, 3.66), "apache": (15.5, 2.0),
        "suv": (5.70, 2.20), "motorcycle": (2.25, 0.95), "technical": (5.90, 2.00), "swat": (6.10, 2.40),
        "sedan": (4.85, 1.84), "box_truck": (7.50, 2.50)}


def main(argv) -> int:
    if len(argv) < 2:
        print(__doc__)
        return 2
    src, dst = argv[0], argv[1]
    px = float(argv[argv.index("--px") + 1]) if "--px" in argv else 8.0
    floor = float(argv[argv.index("--floor") + 1]) if "--floor" in argv else 0.0
    if "--all" in argv:
        floor = None
    doc = yaml.safe_load(open(src, encoding="utf-8"))
    w = doc["world"]
    st = doc.get("studio") or {}
    x0, x1, z0, z1 = w["bounds"]
    W, H = int((x1 - x0) * px) + 1, int((z1 - z0) * px) + 1
    img = Image.new("RGB", (W, H), (24, 26, 30))
    d = ImageDraw.Draw(img)

    def P(x, z):                       # +Z north is up in the image
        return ((x - x0) * px, (z1 - z) * px)

    boxes = [(b, False) for b in w.get("boxes", [])] + [(b, True) for b in st.get("boxes", [])]
    boxes += [(b, True) for b in st.get("teaching_boxes", [])]
    flat = []
    for b, studio in boxes:
        if "stairs" in b:
            s = b["stairs"]
            for i in range(int(s["count"])):
                xa = s["x0"] + i * s["step_m"]
                flat.append(({"id": b["id"], "min": [xa, 0, s["z_min"]], "max": [xa + s["step_m"], (i + 1) * s["rise_m"], s["z_max"]],
                              "material": s.get("material", "concrete"), "flags": s.get("flags", ["solid"])}, studio))
        else:
            flat.append((b, studio))
    every = list(flat)
    if floor is not None:
        flat = [(b, s) for b, s in flat if b["min"][1] < floor + 2.6 and b["max"][1] > floor - 0.05]
    flat.sort(key=lambda t: t[0]["max"][1])
    for b, studio in flat:
        if b["id"] == "ground" or b.get("material") == "bedrock" and b["max"][1] <= 0.0:
            continue
        fl = b.get("flags") or []
        base = MAT.get(b.get("material", "concrete"), (150, 150, 150))
        hgt = max(0.0, min(1.0, b["max"][1] / 12.0))
        col = tuple(int(c * (0.45 + 0.55 * hgt)) for c in base)
        if "structural" in fl or "destructible" in fl and b.get("material") != "glass":
            col = (200, 70, 60)
        if "light" in fl:
            col = (250, 220, 90)
        a, c = P(b["min"][0], b["max"][2]), P(b["max"][0], b["min"][2])
        rect = [min(a[0], c[0]), min(a[1], c[1]), max(a[0], c[0]), max(a[1], c[1])]
        if "solid" not in fl and "light" not in fl:
            d.rectangle(rect, outline=col)
        else:
            d.rectangle(rect, fill=col, outline=(255, 255, 255) if studio else None)
    if "--nav" in argv:                 # what the C++ AI can walk: islands tinted, the main one green
        import os
        import types
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import missionkit
        world = [dict(b, flags=b.get("flags") or []) for b, studio in every if not studio]
        lv = types.SimpleNamespace(bounds=w["bounds"], nav_height=w.get("nav_height_m", 8.0), world=world)
        ng = missionkit.NavGrid(lv, [t["box"] for t in doc.get("traps") or [] if t.get("kind") == "lockdown_door"])
        main = max(range(len(ng.sizes)), key=lambda k: ng.sizes[k]) if ng.sizes else -1
        cs = ng.CELL * px
        for j in range(ng.rows):
            for i in range(ng.cols):
                k = ng.island[j * ng.cols + i]
                if k < 0:
                    continue
                col = (40, 120, 60) if k == main else ((k * 97) % 200 + 55, (k * 57) % 120 + 40, (k * 151) % 200 + 55)
                x, z = ng.x0 + i * ng.CELL, ng.z0 + (j + 1) * ng.CELL
                q = P(x, z)
                d.rectangle([q[0], q[1], q[0] + cs - 1, q[1] + cs - 1], outline=col)
    for v in doc.get("volumes") or []:
        cx, cz = v["center"][0], v["center"][2]
        r = v["radius_m"] * px
        p = P(cx, cz)
        col = (255, 120, 255) if v["id"].startswith(("portal", "roadblock", "lz")) else (90, 255, 140)
        d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], outline=col, width=2)
        d.text((p[0] + r + 2, p[1] - 6), v["id"], fill=col)
    for v in (w.get("vehicles") or []) + (st.get("vehicles") or []):
        ln, wd = DIMS.get(v["type"], (4.0, 2.0))
        yaw = v.get("yaw", 0.0)
        fx, fz = math.sin(yaw), math.cos(yaw)
        rx, rz = fz, -fx
        cx, cz = v["pos"][0], v["pos"][2]
        pts = [P(cx + fx * ln / 2 * sa + rx * wd / 2 * sb, cz + fz * ln / 2 * sa + rz * wd / 2 * sb)
               for sa, sb in ((1, 1), (1, -1), (-1, -1), (-1, 1))]
        d.polygon(pts, outline=(255, 170, 40), width=2)
        d.text(P(cx, cz), v["type"], fill=(255, 170, 40))
    for a in (w.get("agents") or []) + (st.get("agents") or []):
        pts = [P(p[0], p[1]) for p in a.get("patrol") or a.get("route") or []]
        if len(pts) > 1:
            d.line(pts, fill=(255, 80, 80), width=1)
        p = P(a["pos"][0], a["pos"][1])
        r = 4 if a.get("role") in ("guard", "radio_operator") else 7
        d.ellipse([p[0] - r, p[1] - r, p[0] + r, p[1] + r], fill=(255, 60, 60))
        d.text((p[0] + 6, p[1] - 6), a["id"], fill=(255, 140, 140))
    for it in doc.get("intel") or []:
        p = P(it["pos"][0], it["pos"][2])
        d.regular_polygon((p[0], p[1], 7), 5, fill=(80, 200, 255))
        d.text((p[0] + 8, p[1] - 6), f"F{int(it['file']):02d}", fill=(80, 200, 255))
    sp = w["player_spawn"]
    yaw = float(st.get("spawn_yaw", 0.0))
    p = P(sp[0], sp[2])
    q = P(sp[0] + math.sin(yaw) * 3, sp[2] + math.cos(yaw) * 3)
    d.ellipse([p[0] - 6, p[1] - 6, p[0] + 6, p[1] + 6], fill=(60, 230, 90))
    d.line([p, q], fill=(60, 230, 90), width=3)
    if "--paths" in argv:
        pj = json.load(open(argv[argv.index("--paths") + 1]))
        pts = [P(wp["p"][0], wp["p"][2]) for s in pj["stages"] for wp in s["approach"] + s["path"]]
        if len(pts) > 1:
            d.line(pts, fill=(255, 255, 255), width=2)
    if "--route" in argv:
        txt = open(argv[argv.index("--route") + 1]).read()
        pts = [P(float(m.group(1)), float(m.group(3))) for m in re.finditer(r"to\(([-\d.]+)f, ([-\d.]+)f, ([-\d.]+)f", txt)]
        if len(pts) > 1:
            d.line(pts, fill=(120, 255, 255), width=2)
    # 10 m grid ticks
    for gx in range(int(math.ceil(x0 / 10)) * 10, int(x1) + 1, 10):
        d.line([P(gx, z1), P(gx, z1 - 1.5)], fill=(255, 255, 255))
    for gz in range(int(math.ceil(z0 / 10)) * 10, int(z1) + 1, 10):
        d.line([P(x0, gz), P(x0 + 1.5, gz)], fill=(255, 255, 255))
    d.text((6, 6), f"{doc.get('mission')}  {x1 - x0:.0f} x {z1 - z0:.0f} m  ({len(flat)} boxes)", fill=(255, 255, 255))
    img.save(dst)
    print(f"planview: wrote {dst} ({W}x{H})")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
