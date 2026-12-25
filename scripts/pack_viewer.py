#!/usr/bin/env python3
"""Inline a simulation trace into the replay debugger so it runs offline.

The Arena workspace preview renders HTML inside a sandboxed iframe with no
network access, so fetch()ing trace_rainline.json from the viewer would fail.
This script produces a single self-contained HTML file instead.

    python3 scripts/pack_viewer.py \
        --trace build/trace_rainline.json \
        --template viewer/index.html \
        --out viewer/replay_rainline.html

It also packs the M3 Controls Lab, embedding the device database and the
routing fixture the C++ input router emitted, so the browser port can be
checked frame-for-frame against the engine:

    python3 scripts/pack_viewer.py --controls \
        --out viewer/controls_lab.html
"""
from __future__ import annotations

import argparse
import json
import os
import sys


CONCEPTS = ["PATROL", "INVESTIGATE", "DISGUISE_CHECK", "RADIO_CALL", "SUPPRESS", "FLANK_L",
            "FLANK_R", "BREACH_COVER", "COVER_DIVE", "VENOM_POP", "TERROR_FLINCH", "ANTI_ARMOR",
            "SEARCH", "EVADE", "REGROUP", "WITNESS_REPORT"]


def load_brain(path: str) -> dict:
    """Parse content/data/ai_concepts.weights into {concepts,sensors,w,b}."""
    sensors, w, b = [], [], []
    with open(path, "r", encoding="utf-8") as fh:
        for line in fh:
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            if line.startswith("GRIDFALL_CONCEPTS"):
                continue
            parts = line.split()
            vals = [float(v) for v in parts[:16]]
            if len(vals) != 16:
                continue
            if len(w) < len(CONCEPTS):
                w.append(vals)
            else:
                b = vals
    sensors = ["sight_conf", "distance", "light", "player_speed", "player_crouch", "is_radio_op",
               "squad_casualty", "squad_size", "venom_active", "heat", "self_hp", "alarm",
               "last_known_age", "noise", "disguise_miss", "is_atu"]
    return {"concepts": CONCEPTS, "sensors": sensors, "w": w, "b": b}


# ---------------------------------------------------------------------------
#  input profile database -> JSON (mirrors src/input/devices.hpp parsing)
# ---------------------------------------------------------------------------
SEM_NAMES = ["south", "east", "west", "north", "l1", "r1", "l2", "r2", "l3", "r3",
             "back", "start", "guide", "dup", "ddown", "dleft", "dright",
             "touchpad", "mute", "paddle1", "paddle2", "paddle3", "paddle4", "pinch", "gaze"]

KIND = {"keyboard_mouse": "keyboard_mouse", "gamepad": "gamepad", "dualsense": "dualsense",
        "dualshock": "dualshock", "xbox": "xbox", "switch": "switch", "steamdeck": "steamdeck",
        "spatial": "spatial", "touch": "touch", "xrhand": "xrhand", "adaptive": "adaptive"}
SCHEME = {"keymouse": "keymouse", "gamepad": "gamepad", "touch": "touch", "xr": "xr"}
FEATURES = {"rumble": 1, "haptics": 2, "gyro": 4, "accel": 8, "touchpad": 16, "adaptive": 32,
            "lightbar": 64, "playerleds": 128, "mute": 256, "paddles": 512, "spatial6dof": 1024,
            "handtrack": 2048, "touchscreen": 4096, "pointer": 8192, "keyboard": 16384}
BUS = {"usb": 1, "bluetooth": 2, "virtual": 3}


def crc16(text: str) -> int:
    crc = 0xFFFF
    for ch in text:
        crc ^= (ord(ch) & 0xFF) << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def load_profiles(path: str) -> list:
    profiles: list = []
    cur = None
    with open(path, "r", encoding="utf-8") as fh:
        for raw in fh:
            line = raw.strip()
            if not line or line.startswith("#"):
                continue
            if line.startswith("DEVICE "):
                parts = line[7:].split(None, 1)
                cur = {"id": parts[0], "name": parts[1] if len(parts) > 1 else parts[0],
                       "kind": "unknown", "scheme": "gamepad", "vid": 0, "pid": 0, "bus_mask": 0,
                       "name_crc": 0, "features": 0, "buttons": [{"src": 0, "index": 0, "hat": 0, "pivot": 0}
                                                                 for _ in SEM_NAMES],
                       "axis_map": [0, 1, 2, 3, 4, 5, 6, 7], "deadzone_in": 0.18,
                       "deadzone_out": 0.12, "look_speed": 2.6, "invert_y": False, "priority": 0}
                profiles.append(cur)
                continue
            if cur is None:
                continue
            if line == "END":
                cur = None
                continue
            key, _, val = line.partition(" ")
            val = val.strip()
            if key == "kind":
                cur["kind"] = KIND.get(val, "unknown")
            elif key == "scheme":
                cur["scheme"] = SCHEME.get(val, "gamepad")
            elif key == "features":
                mask = 0
                for f in val.split(","):
                    mask |= FEATURES.get(f.strip(), 0)
                cur["features"] = mask
            elif key == "match":
                for tok in val.split():
                    k, _, v = tok.partition("=")
                    if k == "vid":
                        cur["vid"] = int(v, 16)
                    elif k == "pid":
                        cur["pid"] = int(v, 16)
                    elif k == "crc":
                        cur["name_crc"] = int(v, 16)
                    elif k == "bus" and v in BUS:
                        cur["bus_mask"] |= 1 << BUS[v]
            elif key == "layout":
                for item in val.split(","):
                    sem, _, phys = item.partition(":")
                    if sem not in SEM_NAMES:
                        continue
                    idx = SEM_NAMES.index(sem)
                    b = {"src": 0, "index": 0, "hat": 0, "pivot": 0}
                    if phys.startswith("b"):
                        b = {"src": 1, "index": int(phys[1:] or 0), "hat": 0, "pivot": 0}
                    elif phys.startswith("h"):
                        hat, _, hv = phys[1:].partition(".")
                        b = {"src": 4, "index": int(hat or 0), "hat": int(hv or 0), "pivot": 0}
                    elif phys.startswith("-a"):
                        b = {"src": 3, "index": int(phys[2:] or 0), "hat": 0, "pivot": 0}
                    elif phys.startswith("a"):
                        b = {"src": 2, "index": int(phys[1:] or 0), "hat": 0, "pivot": 0}
                    cur["buttons"][idx] = b
            elif key == "axes":
                names = {"lx": 0, "ly": 1, "rx": 2, "ry": 3, "lt": 4, "rt": 5}
                for item in val.split(","):
                    n, _, i = item.partition("=")
                    if n in names and i:
                        cur["axis_map"][names[n]] = int(i)
            elif key == "deadzone":
                parts = val.split()
                cur["deadzone_in"] = float(parts[0])
                cur["deadzone_out"] = float(parts[1]) if len(parts) > 1 else 0.12
            elif key == "look_speed":
                cur["look_speed"] = float(val)
            elif key == "invert_y":
                cur["invert_y"] = val not in ("0", "", "false")
            elif key == "priority":
                cur["priority"] = int(val)
    return profiles


def pack_controls(args) -> int:
    with open(args.template, "r", encoding="utf-8") as fh:
        html = fh.read()
    profiles = load_profiles(args.controls_db)
    routing = None
    if os.path.isfile(args.routing):
        with open(args.routing, "r", encoding="utf-8") as fh:
            routing = json.load(fh)
    marker = "<!--__GRIDFALL_CONTROLS__-->"
    blob = ("<script>window.__GRIDFALL_PROFILES__ = " + json.dumps(profiles, separators=(",", ":")) +
            "; window.__GRIDFALL_ROUTING__ = " + json.dumps(routing, separators=(",", ":")) + ";</script>")
    if marker in html:
        out = html.replace(marker, blob, 1)
    elif "window.__GRIDFALL_PROFILES__ = [" in html:
        # re-packing an already packed lab: swap the embedded data wholesale so
        # the lab can be regenerated as often as the fixture changes.
        head = html.index("<script>window.__GRIDFALL_PROFILES__ = [")
        tail = html.index("</script>", head) + len("</script>")
        out = html[:head] + blob + html[tail:]
    else:
        print("pack_viewer: controls marker not found", file=sys.stderr)
        return 1
    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as fh:
        fh.write(out)
    scen = len(routing["scenarios"]) if routing else 0
    frames = sum(len(s["inputs"]) for s in routing["scenarios"]) if routing else 0
    print(f"pack_viewer: wrote {args.out} ({len(out) // 1024} KiB, {len(profiles)} profiles, "
          f"{scen} routing scenarios, {frames} frames)")
    return 0


def pack_art():
    import base64
    import hashlib
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    lock_path = os.path.join(root, "content", "art", "art.lock.json")
    man_path = os.path.join(root, "tools", "assets", "manifest.json")
    if not os.path.exists(lock_path):
        print("pack_viewer: content/art/art.lock.json missing - run tools/assets/build_assets.py", file=sys.stderr)
        return None
    with open(lock_path, "r", encoding="utf-8") as fh:
        lock = json.load(fh)
    with open(man_path, "r", encoding="utf-8") as fh:
        manifest = json.load(fh)
    by_id = {a["id"]: a for a in manifest["assets"]}
    files, credits = {}, []
    for rel, ent in sorted(lock["outputs"].items()):
        with open(os.path.join(root, rel), "rb") as fh:
            data = fh.read()
        if hashlib.sha256(data).hexdigest() != ent["sha256"]:
            print(f"pack_viewer: {rel} does not match its pinned sha256 in art.lock.json", file=sys.stderr)
            return None
        key = rel[len("content/art/"):]
        files[key] = base64.b64encode(data).decode("ascii")
        a = by_id.get(ent["asset"], {})
        credits.append({"file": key, "asset": ent["asset"], "license": ent["license"],
                        "copyright": a.get("copyright", ""), "source": a.get("source", ""),
                        "sha256": ent["sha256"]})
    art = {"files": files, "credits": credits}
    return "<script>window.__GRIDFALL_ART__ = " + json.dumps(art, separators=(",", ":")) + ";</script>"


def pack_notices():
    """Third-party notices for what the studio page redistributes: the MIT notice
    of the Rocketbox avatars, the CC0 statements of the lantern and the HDRI, and
    the licences of the toolchain runtime linked into the embedded wasm. MIT and
    BSD-2 require the notice in every copy, so it travels inside the page as a
    text/plain block the studio's "notices" panel shows. CC-BY assets get an
    attribution section; any other licence stops the pack."""
    import hashlib
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    with open(os.path.join(root, "tools", "assets", "manifest.json"), "r", encoding="utf-8") as fh:
        manifest = json.load(fh)

    def text(rel, sha):
        with open(os.path.join(root, rel), "rb") as fh:
            data = fh.read()
        if hashlib.sha256(data).hexdigest() != sha:
            raise ValueError(f"{rel} does not match its pinned sha256 in tools/assets/manifest.json")
        return data.decode("utf-8")

    parts = ["GRIDFALL / Scorpion Venom Engine - third-party notices for this page.",
             "Engine, studio, renderer, WASI host and tools: original code, (c) Julian Cassius Subban / JCS Technologies.",
             "Full list: docs/THIRD_PARTY.md. Licence texts: docs/licenses/.", ""]
    mit = {}
    cc0 = []
    ccby = {}
    for a in manifest["assets"]:
        ev = a.get("license_evidence") or {}
        lic = a["license"]
        if lic == "MIT":
            mit.setdefault(ev["file"], (ev["sha256"], []))[1].append(f"{a['out']} ({a['source']})")
        elif lic == "CC0-1.0":
            cc0.append(f"  {a['out']}: {a['source']}; {a['copyright']}; {lic}")
        elif lic.startswith("CC-BY-") and "-SA" not in lic and "-NC" not in lic and "-ND" not in lic:
            # attribution licences: each asset is credited with its licence and link
            ccby.setdefault(lic, []).append(f"  {a['out']}: {a['source']}; {a['copyright']}; {lic} ({a.get('license_url', '')})")
        else:
            raise ValueError(f"pack_notices: no notice format for licence {lic} ({a['id']})")
    for rel, (sha, users) in mit.items():
        parts += ["=" * 72, "Placeholder art under the MIT licence:"] + ["  " + u for u in users]
        parts += ["-" * 72, text(rel, sha).strip(), ""]
    if cc0:
        parts += ["=" * 72, "Placeholder art dedicated to the public domain (CC0-1.0,",
                  "https://creativecommons.org/publicdomain/zero/1.0/legalcode); credited anyway:"] + cc0 + [""]
    for lic, rows in sorted(ccby.items()):
        parts += ["=" * 72, f"Placeholder art under {lic}; attribution:"] + rows + [""]
    rt = manifest.get("runtime_notices") or {}
    if rt.get("files"):
        parts += ["=" * 72, f"Toolchain runtime linked into {rt.get('applies_to', 'the embedded wasm')}:"]
        for f in rt["files"]:
            parts += ["-" * 72, f"{f['covers']}  [{f['file']}]", "-" * 72, text(f["file"], f["sha256"]).strip(), ""]
    body = "\n".join(parts).replace("</", "<\\/")
    return ('<script type="text/plain" id="gf-third-party-notices">\n' + body + "\n</script>")


SIM_FILES = ["content/data/gameplay.cfg", "content/data/ordnance.cfg", "content/data/ai_concepts.weights",
             "content/data/arrest_charges.txt", "content/data/winters_files.cfg",
             "content/missions/bin/m1_rainline_infiltration.gmb"]


def pack_sim():
    import base64
    import hashlib
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    meta_path = os.path.join(root, "viewer", "sim", "gridfall_sim.json")
    wasm_path = os.path.join(root, "viewer", "sim", "gridfall_sim.wasm")
    host_path = os.path.join(root, "viewer", "shared", "gridfall_wasi.js")
    if not (os.path.exists(meta_path) and os.path.exists(wasm_path)):
        print("pack_viewer: viewer/sim/gridfall_sim.wasm missing - run scripts/build_wasm.sh", file=sys.stderr)
        return None
    with open(meta_path, "r", encoding="utf-8") as fh:
        meta = json.load(fh)
    with open(wasm_path, "rb") as fh:
        wasm = fh.read()
    if hashlib.sha256(wasm).hexdigest() != meta["sha256"]:
        print("pack_viewer: gridfall_sim.wasm does not match gridfall_sim.json", file=sys.stderr)
        return None
    with open(host_path, "r", encoding="utf-8") as fh:
        host = fh.read()
    files = {}
    for rel in SIM_FILES:
        with open(os.path.join(root, rel), "rb") as fh:
            files[rel] = base64.b64encode(fh.read()).decode("ascii")
    # the golden state hash the in-page run is judged against (gate 7's reference)
    with open(os.path.join(root, "content", "golden", "rainline.hash"), "r", encoding="utf-8") as fh:
        golden = fh.read().strip()
    sim = {"meta": meta, "wasm": base64.b64encode(wasm).decode("ascii"), "files": files, "host": host,
           "golden": golden}
    payload = json.dumps(sim, separators=(",", ":")).replace("</", "<\\/")
    return ("<script>\n" + host.replace("</script", "<\\/script") + "\n</script>\n"
            "<script>window.__GRIDFALL_SIM__ = " + payload + ";</script>")


# ---------------------------------------------------------------------------
#  Level registry (tools/levels/ generates the YAML; the studio plays it)
# ---------------------------------------------------------------------------
LEVEL_FILES = [
    # (registry id, mission YAML) - the first entry is the default boot level in a browser
    ("recess_rush", "content/missions/m0_recess_rush.yaml"),
]


def level_files(root: str) -> list:
    """LEVEL_FILES, then every campaign mission (m2..m9) whose YAML carries a `studio:` section
    (tools/levels/build_mN.py writes one): registry id = studio.level_id, in mission order."""
    import yaml  # PyYAML, as gridc
    out = list(LEVEL_FILES)
    mdir = os.path.join(root, "content", "missions")
    for name in sorted(os.listdir(mdir)):
        if not (len(name) > 3 and name[0] == "m" and name[1] in "23456789" and name[2] == "_" and name.endswith(".yaml")):
            continue
        rel = "content/missions/" + name
        with open(os.path.join(root, rel), "r", encoding="utf-8") as fh:
            text = fh.read()
        if "\nstudio:" not in text:
            continue
        st = (yaml.safe_load(text) or {}).get("studio") or {}
        out.append((str(st.get("level_id") or name[:-5]), rel))
    return out
LEVEL_MATS = {"glass": 0, "drywall": 1, "concrete": 2, "steel": 3, "bedrock": 4}
LEVEL_FLAGS = {"solid": 1, "destructible": 2, "light": 4, "sound_portal": 8, "cover": 16, "structural": 32}


def _winters_titles(root: str) -> dict:
    out = {}
    path = os.path.join(root, "content", "data", "winters_files.cfg")
    with open(path, "r", encoding="utf-8") as fh:
        for line in fh:
            line = line.strip()
            if line.startswith("file.") and ".title" in line and "=" in line:
                key, _, val = line.partition("=")
                n = int(key.split(".")[1])
                out[n] = val.strip().strip('"')
    return out


def level_json(root: str, rid: str, rel: str) -> dict:
    """One mission YAML -> the browser level record (numeric box ids, studio data resolved)."""
    import yaml  # PyYAML, as gridc
    with open(os.path.join(root, rel), "r", encoding="utf-8") as fh:
        doc = yaml.safe_load(fh)
    w = doc["world"]
    st = dict(doc.get("studio") or {})
    gone = set(st.pop("remove", []) or [])
    boxes, ids = [], {}

    def add(b, studio):
        if b["id"] in gone:
            return
        rec = {"id": len(boxes), "name": b["id"], "min": [float(v) for v in b["min"]],
               "max": [float(v) for v in b["max"]], "mat": LEVEL_MATS[b.get("material", "concrete")],
               "flags": sum(LEVEL_FLAGS[f] for f in (b.get("flags") or []))}
        if "color" in b:
            rec["col"] = [round(float(c), 3) for c in b["color"]]
        m = b.get("member")
        if m:
            rec["graph"] = m["graph"]
            rec["hp"] = float(b.get("hp_studio", m["hp"]))
            if m.get("supported_by"):
                rec["supports"] = list(m["supported_by"])
        for k in ("tag", "seethrough", "falls_with"):
            if k in b:
                rec[k] = b[k]
        if studio:
            rec["studio"] = 1
        ids[b["id"]] = rec["id"]
        boxes.append(rec)

    for b in w.get("boxes") or []:
        if "stairs" in b:                              # a gridc stair run, expanded as simulation.hpp does
            s = b["stairs"]
            for k in range(int(s["count"])):
                add({"id": f"{b.get('id', 'stairs')}#{k}", "material": s.get("material", "concrete"),
                     "flags": s.get("flags", ["solid"]),
                     "min": [s["x0"] + k * s["step_m"], 0.0, s["z_min"]],
                     "max": [s["x0"] + (k + 1) * s["step_m"], s["rise_m"] * (k + 1), s["z_max"]]}, False)
            continue
        add(b, False)
    for b in st.pop("boxes", []) or []:
        add(b, True)
    for b in st.pop("teaching_boxes", []) or []:
        add(dict(b, material=b.get("material", "concrete")), True)
    shutters = []
    for sh in st.pop("shutters", []) or []:
        add({"id": sh["id"], "min": sh["min"], "max": sh["max"], "material": "steel", "flags": ["solid"],
             "color": sh.get("color", [0.6, 0.2, 0.12])}, True)
        shutters.append(dict(sh, box=ids[sh["id"]]))
    for rec in boxes:
        if "supports" in rec:
            rec["supports"] = [ids[n] for n in rec["supports"] if n in ids]
        if "falls_with" in rec:
            rec["falls_with"] = ids.get(rec["falls_with"], -1)
    extras = st.pop("agent_extras", {}) or {}
    agents = []
    for a in w.get("agents") or []:
        rec = dict(a)
        rec.update(extras.get(a["id"], {}))
        agents.append(rec)
    for a in st.pop("agents", []) or []:
        agents.append(dict(a))
    titles = _winters_titles(root)
    intel = [dict(it, title=titles.get(int(it["file"]), f"WINTERS FILE {int(it['file']):02d}"))
             for it in (doc.get("intel") or [])]
    for g in st.get("gates", []) or []:
        g["box_id"] = ids.get(g["box"], -1)
    return {
        "id": rid, "mission": doc.get("mission", rid), "district": doc.get("district", ""),
        "bounds": w.get("bounds"), "spawn": w.get("player_spawn"), "boxes": boxes,
        "volumes": doc.get("volumes") or [], "agents": agents, "vehicles": w.get("vehicles") or [],
        "intel": intel, "loadout": doc.get("loadout") or {}, "objectives": doc.get("objectives") or [],
        "traps": doc.get("traps") or [], "graphs": w.get("graphs") or [], "shutters": shutters, "studio": st,
    }


def pack_levels():
    """The level registry + the level runtime and tutorial director scripts (inlined after the
    studio's main script so they can wrap its live-play functions)."""
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
    files = level_files(root)
    levels = [level_json(root, rid, rel) for rid, rel in files]
    payload = json.dumps({"default": files[0][0], "levels": levels},
                         separators=(",", ":")).replace("</", "<\\/")
    parts = ["<script>window.__GRIDFALL_LEVELS__ = " + payload + ";</script>"]
    for name in ("gridfall_level.js", "gridfall_tutorial.js", "gridfall_mission.js"):
        src = os.path.join(root, "viewer", "shared", name)
        if name == "gridfall_mission.js" and not os.path.exists(src):
            continue                                   # the campaign mission director (optional)
        with open(src, "r", encoding="utf-8") as fh:
            parts.append("<script>\n" + fh.read().replace("</script", "<\\/script") + "\n</script>")
    return "\n".join(parts)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--trace", default="build/trace_rainline.json")
    ap.add_argument("--template", default="viewer/index.html")
    ap.add_argument("--out", default="viewer/replay_rainline.html")
    ap.add_argument("--brain", default=None, help="ai_concepts.weights to embed (studio)")
    ap.add_argument("--controls", action="store_true", help="pack the M3 Controls Lab instead of a trace")
    ap.add_argument("--controls-db", default="content/data/input_profiles.cfg")
    ap.add_argument("--routing", default="content/golden/input_routing.json")
    args = ap.parse_args()

    if args.controls:
        if args.template == "viewer/index.html":
            args.template = "viewer/controls_lab.html"
        if args.out == "viewer/replay_rainline.html":
            args.out = "viewer/controls_lab.html"
        return pack_controls(args)

    if not os.path.exists(args.trace):
        print(f"pack_viewer: missing trace '{args.trace}' - run "
              f"'gridfall_runtime --demo --trace {args.trace}' first", file=sys.stderr)
        return 1
    with open(args.trace, "r", encoding="utf-8") as fh:
        trace = json.load(fh)
    with open(args.template, "r", encoding="utf-8") as fh:
        html = fh.read()

    payload = json.dumps(trace, separators=(",", ":"))
    brain = load_brain(args.brain) if args.brain else None

    # the shared web input transport (viewer/shared/gridfall_input.js): one
    # source for the studio's gamepad / touch / WebHID code, checked by gate 21
    input_marker = "<!--__GRIDFALL_INPUT__-->"
    if input_marker in html:
        js_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "viewer", "shared", "gridfall_input.js")
        with open(js_path, "r", encoding="utf-8") as fh:
            input_js = fh.read()
        html = html.replace(input_marker, "<script>\n" + input_js.replace("</script", "<\\/script") + "\n</script>", 1)

    # the shared acoustics port + procedural WebAudio engine (viewer/shared/
    # gridfall_audio.js): checked against the C++ golden by gate 25
    audio_marker = "<!--__GRIDFALL_AUDIO__-->"
    if audio_marker in html:
        js_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "viewer", "shared", "gridfall_audio.js")
        with open(js_path, "r", encoding="utf-8") as fh:
            audio_js = fh.read()
        # the mixer (viewer/shared/gridfall_mixer.js: mixer model, automatic
        # mix, options panel) is packed right behind the engine it drives
        mixer_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "viewer", "shared", "gridfall_mixer.js")
        with open(mixer_path, "r", encoding="utf-8") as fh:
            mixer_js = fh.read()
        html = html.replace(audio_marker, audio_marker + "\n<script>\n" + mixer_js.replace("</script", "<\\/script") + "\n</script>", 1)
        html = html.replace(audio_marker, "<script>\n" + audio_js.replace("</script", "<\\/script") + "\n</script>", 1)

    # the Grid's Bayesian belief map (viewer/shared/gridfall_belief.js): the
    # engine's log-odds evaluator in JavaScript, checked bit for bit by gate 27
    belief_marker = "<!--__GRIDFALL_BELIEF__-->"
    if belief_marker in html:
        js_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "viewer", "shared", "gridfall_belief.js")
        with open(js_path, "r", encoding="utf-8") as fh:
            belief_js = fh.read()
        html = html.replace(belief_marker, "<script>\n" + belief_js.replace("</script", "<\\/script") + "\n</script>", 1)

    # WS-8 photoreal renderer (viewer/shared/gridfall_render.js)
    render_marker = "<!--__GRIDFALL_RENDER__-->"
    if render_marker in html:
        js_path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "viewer", "shared", "gridfall_render.js")
        with open(js_path, "r", encoding="utf-8") as fh:
            render_js = fh.read()
        html = html.replace(render_marker, "<script>\n" + render_js.replace("</script", "<\\/script") + "\n</script>", 1)

    # WS-8 placeholder art: every file listed in content/art/art.lock.json, each
    # checked against its pinned sha256 before it is embedded (gate 1 re-checks
    # the lock against the manifest's licence allow-list)
    art_marker = "<!--__GRIDFALL_ART__-->"
    if art_marker in html:
        blob = pack_art()
        if blob is None:
            return 1
        try:
            notices = pack_notices()
        except (OSError, ValueError, KeyError) as e:
            print(f"pack_viewer: third-party notices: {e}", file=sys.stderr)
            return 1
        html = html.replace(art_marker, notices + "\n" + blob, 1)

    # WS-8: the C++ simulation compiled to wasm32-wasi (scripts/build_wasm.sh),
    # the in-browser WASI host and the content files the demo reads
    sim_marker = "<!--__GRIDFALL_SIM__-->"
    if sim_marker in html:
        blob = pack_sim()
        if blob is None:
            return 1
        html = html.replace(sim_marker, blob, 1)

    # the level registry + runtime (viewer/shared/gridfall_level.js, gridfall_tutorial.js): Level 1
    # "Recess Rush" and any other generated level, playable in PLAY LIVE (gate: check_levels.js)
    level_marker = "<!--__GRIDFALL_LEVEL__-->"
    if level_marker in html:
        try:
            html = html.replace(level_marker, pack_levels(), 1)
        except (OSError, KeyError, ValueError) as e:
            print(f"pack_viewer: levels: {e}", file=sys.stderr)
            return 1

    data_marker = "<!--__GRIDFALL_DATA__-->"
    if data_marker in html:
        blob = "<script>window.__GRIDFALL_TRACE__ = " + payload + ";"
        if brain is not None:
            blob += " window.__GRIDFALL_BRAIN__ = " + json.dumps(brain, separators=(",", ":")) + ";"
        blob += "</script>"
        out = html.replace(data_marker, blob, 1)
    else:
        marker = "<script>\n\"use strict\";"
        if marker not in html:
            print("pack_viewer: template marker not found", file=sys.stderr)
            return 1
        injected = ("<script>window.__GRIDFALL_TRACE__ = " + payload + ";</script>\n" + marker)
        out = html.replace(marker, injected, 1)

    os.makedirs(os.path.dirname(args.out) or ".", exist_ok=True)
    with open(args.out, "w", encoding="utf-8") as fh:
        fh.write(out)
    print(f"pack_viewer: wrote {args.out} "
          f"({len(out)/1024:.0f} KiB, {len(trace['samples'])} samples, {len(trace['events'])} events)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
