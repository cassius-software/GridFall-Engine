#!/usr/bin/env python3
"""gridc - GRIDFALL offline content compiler.

Two jobs, both deterministic and content-addressed:

  gridc codegen  --schema content/schema/components.ecs --out src/generated/components_generated.hpp
        Compiles the ECS component IDL into a C++20 header containing the POD
        component structs, a reflection table (name/type/offset/size) used by the
        inspector, and an X-macro component list used by the ECS registry.

  gridc mission  --yaml content/missions/m1_rainline_infiltration.yaml --out content/missions/x.gmb
        Compiles the declarative GridScript mission DSL into a compact binary
        objective-graph bytecode that the C++ MissionRuntime interprets. Designers
        add missions without touching C++ (dossier acceptance criterion S6).

DEVIATION FROM DOSSIER: the dossier specifies Rust for gridc. The sandbox this was
built in has no cargo/rustc, so gridc is Python 3. The CLI contract, the IDL, the
YAML DSL, and the emitted bytecode format are exactly what a Rust port must honour;
`gridc --version` reports the implementation so the substitution is never silent.
See STATUS.md ("Deviations").
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
import struct
import sys

GRIDC_VERSION = "0.3.0-py"

# --------------------------------------------------------------------------
# shared
# --------------------------------------------------------------------------

CTYPE = {
    "f32": ("float", 1, 4),
    "u32": ("uint32_t", 1, 4),
    "i32": ("int32_t", 1, 4),
    "u16": ("uint16_t", 1, 2),
    "u8": ("uint8_t", 1, 1),
    "bool": ("uint8_t", 1, 1),
    "vec3": ("float", 4, 4),   # xyz + pad -> 16B aligned
    "quat": ("float", 4, 4),   # xyzw
}

OBJ_TYPES = {
    "scan_targets": 0,
    "destroy_structure": 1,
    "reach_volume": 2,
    "interception_lock": 3,
    "eliminate": 4,
    "survive_ticks": 5,
    # WS-5 campaign objectives
    "collect_intel": 6,       # Winters Files picked up in this mission >= count
    "eliminate_target": 7,    # a named agent (boss) is dead
    "execute_target": 8,      # a named agent died to Kira's blade (ghost or execution)
    "interact_volume": 9,     # Kira presses interact inside a volume (plant, taunt, terminal)
}

# --- WS-5: mission world data (GMB v3) -----------------------------------
MATERIALS = {"glass": 0, "drywall": 1, "concrete": 2, "steel": 3, "bedrock": 4}
BOX_FLAGS = {"solid": 1, "destructible": 2, "light": 4, "sound_portal": 8, "cover": 16, "structural": 32}
ROLES = {"guard": 0, "radio_operator": 1, "heavy": 2, "atu_elite": 3, "breacher": 4, "rifleman": 5,
         "thermal_hunter": 6, "phantom": 7, "raptor": 8, "winters": 9, "reaper": 10}
TEAMS = {"grid": 1, "delta": 2}
PLATES = {"head": 1, "torso": 2, "limb": 4}
VEHICLES = {"interceptor": 0, "apc": 1, "tank": 2, "apache": 3, "suv": 4}
WEAPONS = {"none": 0, "suppressed_9mm": 1, "carbine_800": 2, "breacher_12ga": 3, "grenade_40mm": 4,
           "structural_charge": 5, "cqc_blade": 6}
TRAP_KINDS = {"lockdown_door": 1, "explosive": 2, "elite_guards": 3, "delta_strike": 4, "sheriff_cordon": 5}
TRAP_TRIGGERS = {"alarm": 1, "boss_alert": 2, "volume": 3, "intel": 4, "boss_dead": 5}

CONDITIONS = {
    "radio_interrupted": 0,
    "heat_tier": 1,
    "player_detected": 2,
    "collateral": 3,
    "objective_done": 4,
    "mission_complete": 5,
}


def die(msg: str) -> "NoReturn":  # type: ignore[name-defined]
    print(f"gridc: error: {msg}", file=sys.stderr)
    raise SystemExit(1)


# --------------------------------------------------------------------------
# codegen: .ecs IDL -> C++ header
# --------------------------------------------------------------------------

def parse_idl(path: str) -> list[dict]:
    components: list[dict] = []
    cur = None
    with open(path, "r", encoding="utf-8") as fh:
        for lineno, raw in enumerate(fh, 1):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            if line.startswith("component"):
                rest = line[len("component"):].strip()
                if not rest.endswith("{"):
                    die(f"{path}:{lineno}: expected 'component Name {{'")
                name = rest[:-1].strip()
                if not name.isidentifier():
                    die(f"{path}:{lineno}: bad component name '{name}'")
                cur = {"name": name, "fields": [], "line": lineno}
                components.append(cur)
                continue
            if line == "}":
                if cur is None:
                    die(f"{path}:{lineno}: unmatched '}}'")
                if not cur["fields"]:
                    die(f"{path}:{lineno}: component '{cur['name']}' has no fields")
                cur = None
                continue
            if cur is None:
                die(f"{path}:{lineno}: field outside component: {line}")
            parts = line.split()
            if len(parts) != 2:
                die(f"{path}:{lineno}: expected '<name> <type>', got '{line}'")
            fname, ftype = parts
            if ftype not in CTYPE:
                die(f"{path}:{lineno}: unknown type '{ftype}' (known: {', '.join(CTYPE)})")
            if not fname.isidentifier():
                die(f"{path}:{lineno}: bad field name '{fname}'")
            cur["fields"].append({"name": fname, "type": ftype})
    if cur is not None:
        die(f"{path}: unterminated component '{cur['name']}'")
    if not components:
        die(f"{path}: no components defined")
    seen = set()
    for c in components:
        if c["name"] in seen:
            die(f"{path}:{c['line']}: duplicate component '{c['name']}'")
        seen.add(c["name"])
        fseen = set()
        for f in c["fields"]:
            if f["name"] in fseen:
                die(f"{path}:{c['line']}: duplicate field '{f['name']}' in {c['name']}")
            fseen.add(f["name"])
    return components


def emit_header(components: list[dict], source: str, out_path: str) -> str:
    h = []
    a = h.append
    a("// =========================================================================")
    a("// GENERATED FILE - DO NOT EDIT. Produced by tools/gridc from")
    a(f"//   {source}")
    a("// Regenerate:  python3 tools/gridc/gridc.py codegen --schema ... --out ...")
    a("// =========================================================================")
    a("#pragma once")
    a("")
    a("#include <cstddef>")
    a("#include <cstdint>")
    a("#include <iterator>")
    a("")
    a("namespace gridfall::ecs {")
    a("")
    # structs
    for c in components:
        simd = any(f["type"] in ("vec3", "quat") for f in c["fields"])
        max_align = 16 if simd else 4
        a(f"struct alignas({max_align}) {c['name']} {{")
        for f in c["fields"]:
            ctype, count, _ = CTYPE[f["type"]]
            if count > 1:
                a(f"    {ctype} {f['name']}[{count}]{{}};")
            else:
                a(f"    {ctype} {f['name']} = 0;")
        a("};")
        a(f"static_assert(sizeof({c['name']}) % alignof({c['name']}) == 0, \"{c['name']} layout\");")
        a("")
    # reflection
    a("struct FieldMeta { const char* name; const char* type; uint32_t offset; uint32_t elem_size; uint32_t elem_count; };")
    a("struct ComponentMeta {")
    a("    const char* name;")
    a("    uint32_t size;")
    a("    uint32_t align;")
    a("    uint32_t field_count;")
    a("    const FieldMeta* fields;")
    a("};")
    a("")
    for c in components:
        a(f"inline constexpr FieldMeta k{c['name']}Fields[] = {{")
        for f in c["fields"]:
            _, elem_count, elem_size = CTYPE[f["type"]]
            a(f"    {{\"{f['name']}\", \"{f['type']}\", "
              f"uint32_t(offsetof({c['name']}, {f['name']})), {elem_size}, {elem_count}}},")
        a("};")
    a("")
    a("inline constexpr ComponentMeta kComponentMeta[] = {")
    for c in components:
        a(f"    {{\"{c['name']}\", uint32_t(sizeof({c['name']})), uint32_t(alignof({c['name']})), "
          f"uint32_t(std::size(k{c['name']}Fields)), k{c['name']}Fields}},")
    a("};")
    a("inline constexpr uint32_t kComponentCount = uint32_t(std::size(kComponentMeta));")
    a("")
    a("// X-macro component registry: add a component to the IDL and the ECS,")
    a("// serialization, state hashing and inspector all pick it up automatically.")
    a("#define GRIDFALL_COMPONENT_LIST(X) \\")
    for i, c in enumerate(components):
        sep = "" if i == len(components) - 1 else " \\"
        a(f"    X({c['name']}){sep}")
    a("")
    a("inline constexpr const char* kComponentNames[] = {")
    for c in components:
        a(f"    \"{c['name']}\",")
    a("};")
    a("")
    a("} // namespace gridfall::ecs")
    a("")
    text = "\n".join(h)

    # layout report (compile-time sanity, printed by gridc)
    report = []
    for c in components:
        fields = ", ".join(f"{f['name']}:{f['type']}" for f in c["fields"])
        report.append(f"  {c['name']:<14} fields[{len(c['fields'])}]  {fields}")

    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as fh:
        fh.write(text)
    digest = hashlib.sha256(text.encode()).hexdigest()[:16]
    print(f"gridc: codegen {len(components)} components -> {out_path}  sha256:{digest}")
    for r in report:
        print(r)
    return digest


# --------------------------------------------------------------------------
# mission DSL -> binary objective graph
# --------------------------------------------------------------------------

def _as_u32(v, what: str) -> int:
    if isinstance(v, bool) or not isinstance(v, int):
        die(f"{what}: expected integer, got {v!r}")
    return v & 0xFFFFFFFF


def compile_mission(yaml_path: str, out_path: str) -> str:
    try:
        import yaml  # type: ignore
    except ImportError:
        die("PyYAML is required for `gridc mission` (pip install pyyaml)")
    with open(yaml_path, "r", encoding="utf-8") as fh:
        doc = yaml.safe_load(fh)
    if not isinstance(doc, dict):
        die(f"{yaml_path}: top level must be a mapping")

    mission_name = str(doc.get("mission", os.path.splitext(os.path.basename(yaml_path))[0]))
    strings: list[str] = [mission_name, str(doc.get("district", ""))]

    def sid(s: str) -> int:
        if s not in strings:
            strings.append(s)
        return strings.index(s)

    objectives_raw = doc.get("objectives") or []
    if not objectives_raw:
        die(f"{yaml_path}: at least one objective required")
    names = [str(o.get("id", f"obj{i}")) for i, o in enumerate(objectives_raw)]
    if len(set(names)) != len(names):
        die(f"{yaml_path}: duplicate objective ids")

    objectives = []
    for i, o in enumerate(objectives_raw):
        oid = names[i]
        if "type" not in o:
            die(f"{yaml_path}: objective '{oid}' missing 'type'")
        tname = str(o["type"])
        if tname not in OBJ_TYPES:
            die(f"{yaml_path}: objective '{oid}' unknown type '{tname}' (known: {', '.join(OBJ_TYPES)})")
        reqs = []
        for r in o.get("requires") or []:
            if r not in names:
                die(f"{yaml_path}: objective '{oid}' requires unknown '{r}'")
            reqs.append(names.index(str(r)))
        # params: keep the three most useful scalars per objective, mapped by type
        if tname in ("reach_volume", "interact_volume"):
            pa = sid(str(o.get("volume", o.get("boundary_entity_target", ""))))
            pb = float(o.get("radius_m", 2.0))
            # max_heat: the volume only counts while heat is at or below this
            # tier ("extract unseen"); stored +1 so 0 means no limit
            pc = _as_u32(int(o["max_heat"]) + 1, f"{oid}.max_heat") if "max_heat" in o else 0
        elif tname == "collect_intel":
            pa = 0
            pb = float(o.get("count", 1))
            pc = 0
        elif tname in ("eliminate_target", "execute_target"):
            pa = sid(str(o.get("target", "")))
            pb = 1.0
            pc = 0
        elif tname == "destroy_structure":
            pa = sid(str(o.get("target", "")))
            pb = float(o.get("min_members", 1))
            pc = 0
        elif tname == "interception_lock":
            pa = sid(str(o.get("radio_unit_target", "")))
            pb = float(o.get("time_limit_ticks", 90))
            pc = 0
        elif tname == "scan_targets":
            tg = o.get("targets") or []
            pa = sid("|".join(str(t) for t in tg))
            pb = float(len(tg))
            pc = 0
        elif tname == "survive_ticks":
            pa = 0
            pb = float(o.get("ticks", 600))
            pc = 0
        else:
            pa = sid(str(o.get("target", "")))
            pb = float(o.get("count", 1))
            pc = 0
        objectives.append((sid(oid), OBJ_TYPES[tname], reqs, pa, pb, pc))

    branches = []
    for b in doc.get("branch") or []:
        if not isinstance(b, dict) or "when" not in b or "goto" not in b:
            die(f"{yaml_path}: branch entries need 'when' and 'goto'")
        when = str(b["when"])
        cond_key = when.split()[0]
        if cond_key not in CONDITIONS:
            die(f"{yaml_path}: unknown branch condition '{cond_key}' (known: {', '.join(CONDITIONS)})")
        op = ">="
        for cand in (">=", "<=", "==", ">"):
            if cand in when:
                op = cand
                break
        threshold = 0
        tail = when.replace(cond_key, "").replace(op, "").strip()
        if tail:
            try:
                threshold = int(tail)
            except ValueError:
                die(f"{yaml_path}: cannot parse branch threshold from '{when}'")
        goto = str(b["goto"])
        if goto not in names:
            die(f"{yaml_path}: branch goto unknown objective '{goto}'")
        op_code = {">=": 0, "<=": 1, "==": 2, ">": 3}[op]
        branches.append((CONDITIONS[cond_key], op_code, threshold,
                         names.index(goto), sid(str(b.get("label", when)))))

    # ---- volumes (mission geometry now lives in data, not simulation.cpp) ----
    volumes = []
    vnames = set()
    for v in doc.get("volumes") or []:
        if not isinstance(v, dict) or "id" not in v or "center" not in v:
            die(f"{yaml_path}: every volume needs 'id' and 'center'")
        vid = str(v["id"])
        if vid in vnames:
            die(f"{yaml_path}: duplicate volume id '{vid}'")
        vnames.add(vid)
        c = v["center"]
        if not (isinstance(c, (list, tuple)) and len(c) == 3):
            die(f"{yaml_path}: volume '{vid}' center must be [x, y, z]")
        volumes.append((sid(vid), float(c[0]), float(c[1]), float(c[2]),
                        float(v.get("radius_m", 2.5)),
                        float(v.get("min_y", c[1] - 1.0)),
                        float(v.get("max_y", c[1] + 1.0))))

    # ---- cutscene_beats: the 5-Act Save the Cat milestones -------------------
    beats = []
    for b in doc.get("cutscene_beats") or []:
        if not isinstance(b, dict) or "pct" not in b or "label" not in b or "when" not in b:
            die(f"{yaml_path}: cutscene_beats entries need pct, label and when")
        when = str(b["when"])
        cond_key = when.split()[0]
        if cond_key not in CONDITIONS:
            die(f"{yaml_path}: unknown beat condition '{cond_key}'")
        op = ">="
        for cand in (">=", "<=", "==", ">"):
            if cand in when:
                op = cand
                break
        tail = when.replace(cond_key, "").replace(op, "").strip()
        try:
            threshold = int(tail) if tail else 0
        except ValueError:
            die(f"{yaml_path}: cannot parse beat threshold from '{when}'")
        beats.append((_as_u32(b["pct"], f"beat {b['pct']}.pct"), sid(str(b["label"])),
                      CONDITIONS[cond_key], {">=": 0, "<=": 1, "==": 2, ">": 3}[op], threshold))

    rewards = doc.get("rewards") or {}
    intel = _as_u32(intel_of(rewards), "rewards.intel")

    world_blob = compile_world(doc, yaml_path, sid, vnames, names)

    # ---- binary emit ----
    buf = bytearray()
    buf += b"GMB1"
    # version 2 adds volumes + Save-the-Cat beats; version 3 adds the mission
    # world (geometry, structure, agents, vehicles, Winters Files, traps, kit)
    buf += struct.pack("<HH", 3 if world_blob is not None else 2, 0)
    buf += struct.pack("<I", len(strings))
    for s in strings:
        raw = s.encode("utf-8")
        buf += struct.pack("<H", len(raw)) + raw
    buf += struct.pack("<I", len(objectives))
    for (nidx, tcode, reqs, pa, pb, pc) in objectives:
        buf += struct.pack("<HHH", nidx, tcode, len(reqs))
        for r in reqs:
            buf += struct.pack("<H", r)
        buf += struct.pack("<IfI", pa, pb, pc)
    buf += struct.pack("<I", len(branches))
    for (cond, opc, thr, goto, label) in branches:
        buf += struct.pack("<BBhHH", cond, opc, thr, goto, label)
    buf += struct.pack("<I", len(volumes))
    for (vidx, cx, cy, cz, radius, min_y, max_y) in volumes:
        buf += struct.pack("<Hfffff", vidx, cx, cy, cz, radius, min_y)
        buf += struct.pack("<f", max_y)
    buf += struct.pack("<I", len(beats))
    for (pct, label, cond, opc, thr) in beats:
        buf += struct.pack("<BHBBh", pct, label, cond, opc, thr)
    if world_blob is not None:
        buf += world_blob
    buf += struct.pack("<I", intel)

    os.makedirs(os.path.dirname(out_path) or ".", exist_ok=True)
    with open(out_path, "wb") as fh:
        fh.write(bytes(buf))
    digest = hashlib.sha256(bytes(buf)).hexdigest()[:16]
    print(f"gridc: mission '{mission_name}' -> {out_path}")
    print(f"  strings={len(strings)} objectives={len(objectives)} branches={len(branches)} "
          f"volumes={len(volumes)} beats={len(beats)} intel={intel} bytes={len(buf)} sha256:{digest}")
    for i, (nidx, tcode, reqs, pa, pb, pc) in enumerate(objectives):
        tname = [k for k, v in OBJ_TYPES.items() if v == tcode][0]
        req_names = [names[r] for r in reqs]
        print(f"  [{i}] {strings[nidx]:<18} {tname:<20} requires={req_names}")
    for (vidx, cx, cy, cz, radius, min_y, max_y) in volumes:
        print(f"  vol {strings[vidx]:<18} center=({cx:.1f},{cy:.1f},{cz:.1f}) r={radius:.1f} "
              f"y=[{min_y:.1f},{max_y:.1f}]")
    for (pct, label, cond, opc, thr) in beats:
        print(f"  beat {pct:3d}% {strings[label]:<44} when={when_text(cond, opc, thr)}")
    return digest


def _vec(v, n: int, what: str) -> list:
    if not (isinstance(v, (list, tuple)) and len(v) == n):
        die(f"{what}: expected a list of {n} numbers, got {v!r}")
    return [float(x) for x in v]


def _enum(table: dict, v, what: str) -> int:
    key = str(v)
    if key not in table:
        die(f"{what}: unknown value '{key}' (known: {', '.join(table)})")
    return table[key]


def compile_world(doc: dict, yaml_path: str, sid, vnames: set, obj_names: list):
    """GMB v3 world section. Returns None when the mission has no `world:`."""
    w = doc.get("world")
    if w is None:
        return None
    if not isinstance(w, dict):
        die(f"{yaml_path}: world must be a mapping")
    out = bytearray()
    b = _vec(w.get("bounds", [-24, 24, -16, 16]), 4, "world.bounds")
    out += struct.pack("<4f", *b)
    out += struct.pack("<f", float(w.get("nav_height_m", 6.0)))
    out += struct.pack("<3f", *_vec(w.get("player_spawn", [0, 0, 0]), 3, "world.player_spawn"))

    graphs = [str(g) for g in (w.get("graphs") or [])]
    out += struct.pack("<I", len(graphs))
    for g in graphs:
        out += struct.pack("<H", sid(g))

    # boxes: plain boxes and `stairs` runs (expanded by the runtime, so the
    # float maths of each step is the engine's, not this compiler's)
    entries = w.get("boxes") or []
    box_names: list = []
    for i, e in enumerate(entries):
        if not isinstance(e, dict):
            die(f"{yaml_path}: world.boxes[{i}] must be a mapping")
        if "stairs" in e:
            st = e["stairs"]
            n = int(st.get("count", 1))
            box_names += [f"{e.get('id', 'stairs')}#{k}" for k in range(n)]
        else:
            box_names.append(str(e.get("id", f"box{i}")))
    if len(set(box_names)) != len(box_names):
        die(f"{yaml_path}: duplicate world box ids")
    out += struct.pack("<I", len(entries))
    for i, e in enumerate(entries):
        what = f"world.boxes[{i}]"
        if "stairs" in e:
            st = e["stairs"]
            out += struct.pack("<B", 1)
            out += struct.pack("<H", sid(str(e.get("id", "stairs"))))
            out += struct.pack("<fffff", float(st["x0"]), float(st["step_m"]), float(st["rise_m"]),
                               float(st["z_min"]), float(st["z_max"]))
            out += struct.pack("<IBB", int(st["count"]), _enum(MATERIALS, st.get("material", "concrete"), what),
                               _flags(st.get("flags", ["solid"]), what))
            continue
        out += struct.pack("<B", 0)
        out += struct.pack("<H", sid(str(e.get("id", f"box{i}"))))
        out += struct.pack("<3f", *_vec(e["min"], 3, f"{what}.min"))
        out += struct.pack("<3f", *_vec(e["max"], 3, f"{what}.max"))
        out += struct.pack("<BB", _enum(MATERIALS, e.get("material", "concrete"), what),
                           _flags(e.get("flags", ["solid"]), what))
        out += struct.pack("<I", int(e.get("portal_member", 0xFFFFFFFF)) & 0xFFFFFFFF)
        m = e.get("member")
        if m:
            if str(m.get("graph", "")) not in graphs:
                die(f"{what}: member graph '{m.get('graph')}' not in world.graphs")
            out += struct.pack("<B", 1)
            out += struct.pack("<fHf", float(m["hp"]), graphs.index(str(m["graph"])), float(m.get("capacity", 1.5)))
            sup = [str(x) for x in (m.get("supported_by") or [])]
            for x in sup:
                if x not in box_names:
                    die(f"{what}: supported_by unknown box '{x}'")
            out += struct.pack("<B", len(sup))
            for x in sup:
                out += struct.pack("<H", sid(x))
        else:
            out += struct.pack("<B", 0)
    # agents
    agents = w.get("agents") or []
    anames = [str(a.get("id", f"agent{i}")) for i, a in enumerate(agents)]
    if len(set(anames)) != len(anames):
        die(f"{yaml_path}: duplicate agent ids")
    out += struct.pack("<I", len(agents))
    for i, a in enumerate(agents):
        what = f"world.agents[{i}]"
        pos = _vec(a["pos"], 2, f"{what}.pos")
        pat = a.get("patrol") or [pos, pos]
        if len(pat) != 2:
            die(f"{what}: patrol needs exactly two points")
        p0 = _vec(pat[0], 2, f"{what}.patrol[0]")
        p1 = _vec(pat[1], 2, f"{what}.patrol[1]")
        plates = 0
        for pl in a.get("plates") or []:
            plates |= _enum(PLATES, pl, f"{what}.plates")
        hp = float(a.get("hp", 100.0))
        armor = float(a.get("armor_j", 40.0 if plates else 0.0))
        out += struct.pack("<H", sid(anames[i]))
        out += struct.pack("<ff", *pos)
        out += struct.pack("<BH", _enum(ROLES, a.get("role", "guard"), what), int(a.get("squad", 1)))
        out += struct.pack("<4f", p0[0], p0[1], p1[0], p1[1])
        out += struct.pack("<Bff", plates, hp, armor)
        out += struct.pack("<B", _enum(TEAMS, a.get("team", "grid"), what))
        # spawn probe: the agent is dropped onto the first surface below this
        # height (default 8 m: the top of whatever stands there). floor_y puts
        # it on a lower floor - under a gantry, a slab, a catwalk.
        probe = float(a["floor_y"]) + 1.5 if "floor_y" in a else 8.0
        out += struct.pack("<f", probe)
    # vehicles
    veh = w.get("vehicles") or []
    out += struct.pack("<I", len(veh))
    for i, v in enumerate(veh):
        what = f"world.vehicles[{i}]"
        out += struct.pack("<B", _enum(VEHICLES, v["type"], what))
        out += struct.pack("<3f", *_vec(v["pos"], 3, f"{what}.pos"))
        out += struct.pack("<f", float(v.get("yaw", 0.0)))
    # Winters Files pickups
    intel = doc.get("intel") or []
    out += struct.pack("<I", len(intel))
    seen_files = set()
    for i, it in enumerate(intel):
        what = f"intel[{i}]"
        fid = int(it["file"])
        if not 1 <= fid <= 12:
            die(f"{what}: Winters File ids are 1..12")
        if fid in seen_files:
            die(f"{what}: file {fid} placed twice in one mission")
        seen_files.add(fid)
        out += struct.pack("<H", fid)
        out += struct.pack("<3f", *_vec(it["pos"], 3, f"{what}.pos"))
    # traps (Winters' nerve centre and friends)
    traps = doc.get("traps") or []
    out += struct.pack("<I", len(traps))
    for i, t in enumerate(traps):
        what = f"traps[{i}]"
        kind = _enum(TRAP_KINDS, t["kind"], what)
        box = str(t.get("box", ""))
        if kind == 1 and box not in box_names:
            die(f"{what}: lockdown_door needs a world box id")
        trig = _enum(TRAP_TRIGGERS, t.get("trigger", "alarm"), what)
        vol = str(t.get("volume", ""))
        if trig == 3 and vol not in vnames:
            die(f"{what}: trigger volume '{vol}' is not a mission volume")
        portal = str(t.get("portal", ""))
        if kind in (3, 4) and portal not in vnames:
            die(f"{what}: elite_guards / delta_strike need a portal volume")
        agent = str(t.get("agent", ""))
        if agent and agent not in anames:
            die(f"{what}: agent '{agent}' is not a world agent")
        out += struct.pack("<BB", kind, trig)
        out += struct.pack("<HHHH", sid(box) if box else 0xFFFF, sid(vol) if vol else 0xFFFF,
                           sid(portal) if portal else 0xFFFF, sid(agent) if agent else 0xFFFF)
        out += struct.pack("<3f", *_vec(t.get("pos", [0, 0, 0]), 3, f"{what}.pos"))
        out += struct.pack("<ffiH", float(t.get("radius_m", 0.0)), float(t.get("joules", 0.0)),
                           int(t.get("fuse_ticks", 0)), int(t.get("count", 0)))
    # starting kit: campaign missions gate weapons behind Winters Files
    kit = doc.get("loadout") or {}
    out += struct.pack("<BBB", 1 if kit.get("gated", False) else 0,
                       _enum(WEAPONS, kit.get("left", "suppressed_9mm"), "loadout.left"),
                       _enum(WEAPONS, kit.get("right", "breacher_12ga"), "loadout.right"))
    return out


def _flags(v, what: str) -> int:
    f = 0
    for x in (v or []):
        f |= _enum(BOX_FLAGS, x, f"{what}.flags")
    return f


def when_text(cond: int, opc: int, thr: int) -> str:
    names = {v: k for k, v in CONDITIONS.items()}
    ops = {0: ">=", 1: "<=", 2: "==", 3: ">"}
    return f"{names.get(cond, '?')} {ops.get(opc, '?')} {thr}"


def intel_of(rewards) -> int:
    if isinstance(rewards, dict):
        return int(rewards.get("intel", 0))
    return 0


# --------------------------------------------------------------------------
# validate: cheap content lint used by CI
# --------------------------------------------------------------------------

def cmd_validate(args) -> int:
    ok = True
    if args.schema and os.path.exists(args.schema):
        comps = parse_idl(args.schema)
        print(f"gridc: schema OK ({len(comps)} components)")
    elif args.schema:
        print(f"gridc: missing schema {args.schema}", file=sys.stderr)
        ok = False
    for mission in args.mission or []:
        if not os.path.exists(mission):
            print(f"gridc: missing mission {mission}", file=sys.stderr)
            ok = False
            continue
        # compile to a scratch file and compare with the checked-in bytecode:
        # a YAML edit without a recompile is a CI failure, not a silent drift
        import tempfile
        fd, tmp = tempfile.mkstemp(suffix=".gmb")
        os.close(fd)
        try:
            compile_mission(mission, tmp)
            stem = os.path.splitext(os.path.basename(mission))[0]
            shipped = os.path.join(os.path.dirname(mission), "bin", stem + ".gmb")
            with open(tmp, "rb") as a:
                fresh = a.read()
            if not os.path.exists(shipped):
                print(f"gridc: {shipped} is missing (run gridc mission)", file=sys.stderr)
                ok = False
            else:
                with open(shipped, "rb") as b:
                    if b.read() != fresh:
                        print(f"gridc: {shipped} is stale - recompile {mission}", file=sys.stderr)
                        ok = False
                    else:
                        print(f"gridc: {shipped} up to date")
        finally:
            os.remove(tmp)
    if args.data and os.path.exists(args.data):
        ok &= check_data_cfg(args.data)
    elif args.data:
        print(f"gridc: missing data file {args.data}", file=sys.stderr)
        ok = False
    return 0 if ok else 1


REQUIRED_KEYS = [
    "sim.hz", "sim.subticks_per_tick", "time.world_num", "time.world_den",
    "time.player_num", "time.player_den", "physics.gravity",
    "physics.capsule_radius_m", "physics.capsule_height_m",
    "physics.step_height_m", "physics.slope_limit_deg", "physics.move_substeps",
    "ai.radio_window_ticks", "ai.sight_range_m", "ai.hard_sight_range_m",
    "ai.hearing_radius_m", "ai.detection_per_second", "ai.decay_per_second",
    "ai.alert_suspicion", "mat.glass_j", "mat.drywall_j", "mat.concrete_j",
    "mat.steel_j", "venom.impact_multiplier", "venom.neural_debt_per_second",
    "venom.drain_per_second", "nav.tile_m", "nav.agent_radius_m",
]


def check_data_cfg(path: str) -> bool:
    seen = {}
    problems = []
    with open(path, "r", encoding="utf-8") as fh:
        for lineno, raw in enumerate(fh, 1):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            if "=" not in line:
                problems.append(f"{path}:{lineno}: expected key = value")
                continue
            k, v = (t.strip() for t in line.split("=", 1))
            if k in seen:
                problems.append(f"{path}:{lineno}: duplicate key '{k}'")
            seen[k] = v
            try:
                float(v)
            except ValueError:
                problems.append(f"{path}:{lineno}: '{k}' value '{v}' is not numeric")
    for k in REQUIRED_KEYS:
        if k not in seen:
            problems.append(f"{path}: missing required key '{k}'")
    if problems:
        for p_ in problems:
            print("gridc: " + p_, file=sys.stderr)
        return False
    print(f"gridc: data config OK ({len(seen)} keys, {len(REQUIRED_KEYS)} required present)")
    return True


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(prog="gridc", description="GRIDFALL content compiler")
    ap.add_argument("--version", action="version", version=f"gridc {GRIDC_VERSION}")
    sub = ap.add_subparsers(dest="cmd", required=True)

    cg = sub.add_parser("codegen", help="compile .ecs component IDL to C++")
    cg.add_argument("--schema", required=True)
    cg.add_argument("--out", required=True)

    ms = sub.add_parser("mission", help="compile GridScript YAML mission to .gmb bytecode")
    ms.add_argument("--yaml", required=True)
    ms.add_argument("--out", required=True)

    va = sub.add_parser("validate", help="lint schema/mission/data")
    va.add_argument("--schema")
    va.add_argument("--mission", action="append", default=[],
                    help="mission YAML (repeatable); its checked-in bin/<name>.gmb must be up to date")
    va.add_argument("--data")

    args = ap.parse_args(argv)
    if args.cmd == "codegen":
        comps = parse_idl(args.schema)
        emit_header(comps, args.schema, args.out)
        return 0
    if args.cmd == "mission":
        compile_mission(args.yaml, args.out)
        return 0
    if args.cmd == "validate":
        return cmd_validate(args)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
