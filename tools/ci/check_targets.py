#!/usr/bin/env python3
# ===========================================================================
#  tools/ci/check_targets.py - gate for the cross-platform target matrix.
#
#  Cheap (no compiler invoked) invariants that keep scripts/build_cross.py and
#  docs/PORTABILITY.md honest:
#
#    1. target names and per-directory artifact names are unique;
#    2. every target declares os/arch/triple/artifact/families/note;
#    3. every family named in the matrix is actually handled by resolve(), so a
#       target can never be silently unbuildable;
#    4. the matrix still covers the OS + architecture surface the docs promise;
#    5. --list --json runs and every row carries the keys the driver documents;
#    6. the target count in docs/PORTABILITY.md matches the matrix.
#
#  Usage: python3 tools/ci/check_targets.py
# ===========================================================================
from __future__ import annotations

import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "scripts"))

import build_cross  # noqa: E402  (the module under test)

fails: list[str] = []


def check(cond: bool, msg: str) -> None:
    if not cond:
        fails.append(msg)


def main() -> int:
    targets = build_cross.TARGETS
    check(len(targets) >= 20, f"only {len(targets)} targets in the matrix (expected >= 20)")

    # 1. uniqueness
    names = [t.name for t in targets]
    check(len(names) == len(set(names)), "duplicate target names")
    seen = set()
    for t in targets:
        key = (t.name, t.artifact)
        check(key not in seen, f"duplicate artifact for {t.name}")
        seen.add(key)

    # 2. completeness
    for t in targets:
        check(bool(t.os_name and t.arch and t.triple), f"{t.name}: incomplete triple data")
        check(bool(t.artifact), f"{t.name}: no artifact name")
        check(bool(t.families), f"{t.name}: no toolchain families")
        check(bool(t.note), f"{t.name}: no note for the docs table")
        check(t.os_name in {"windows", "linux", "macos", "ios", "android", "web", "wasi"},
              f"{t.name}: unknown os '{t.os_name}'")

    # 3. every declared family is handled inside resolve()
    src = open(os.path.join(ROOT, "scripts", "build_cross.py"), "r", encoding="utf-8").read()
    handled = set(re.findall(r'family == "([\w-]+)"', src))
    for extra in re.findall(r'elif family in \(([^)]*)\)', src):
        handled |= {p.strip().strip('"') for p in extra.split(",")}
    declared = {f for t in targets for f in t.families}
    missing = sorted(declared - handled)
    check(not missing, f"families with no probe in resolve(): {missing}")

    # 4. coverage surface promised by PORTABILITY.md
    oses = {t.os_name for t in targets}
    for want in ("windows", "linux", "macos", "ios", "android", "web", "wasi"):
        check(want in oses, f"no {want} target in the matrix")
    archs = {t.arch for t in targets}
    for want in ("x86_64", "i686", "aarch64", "armv7", "riscv64", "ppc64le", "s390x", "wasm32"):
        check(want in archs, f"no {want} target in the matrix")
    libcs = {t.libc for t in targets}
    for want in ("glibc", "musl", "bionic", "wasi-libc"):
        check(want in libcs, f"no target links against {want}")

    # 5. the driver's own reporting path works and is complete
    try:
        out = subprocess.run([sys.executable, os.path.join(ROOT, "scripts", "build_cross.py"),
                              "--list", "--json"], capture_output=True, text=True, timeout=120)
        check(out.returncode == 0, f"--list --json exited {out.returncode}: {out.stderr[:200]}")
        data = json.loads(out.stdout)
        rows = data.get("targets", [])
        check(len(rows) == len(targets), f"--list reported {len(rows)} rows for {len(targets)} targets")
        for row in rows:
            for key in ("target", "os", "arch", "triple", "artifact", "available", "why_not", "native"):
                check(key in row, f"--list row {row.get('target')} lacks '{key}'")
            check(isinstance(row["available"], bool), f"{row.get('target')}: available is not a bool")
            if row["available"]:
                check(bool(row["toolchain"]), f"{row.get('target')}: available but no toolchain string")
            else:
                check(bool(row["why_not"]), f"{row.get('target')}: unavailable but no reason")
    except Exception as exc:                                   # noqa: BLE001
        fails.append(f"--list --json could not be run: {exc}")

    # 6. docs agree with the matrix
    doc_path = os.path.join(ROOT, "docs", "PORTABILITY.md")
    check(os.path.isfile(doc_path), "docs/PORTABILITY.md is missing")
    if os.path.isfile(doc_path):
        doc = open(doc_path, "r", encoding="utf-8").read()
        m = re.search(r"## 1\. The target matrix \((\d+) targets\)", doc)
        check(bool(m), "PORTABILITY.md lost its '## 1. The target matrix (N targets)' heading")
        if m:
            check(int(m.group(1)) == len(targets),
                  f"PORTABILITY.md says {m.group(1)} targets, the matrix has {len(targets)}")
        for phrase in ("iOS cannot be produced from a `.bat`", "Determinism across platforms is not claimed"):
            check(phrase in doc, f"PORTABILITY.md lost the honesty line: {phrase!r}")

    if fails:
        for f in fails:
            print(f"FAIL targets: {f}")
        return 1
    print(f"PASS targets: {len(targets)} targets across {len(oses)} OS families, "
          f"{len(archs)} architectures, {len(libcs)} libcs; matrix and docs agree")
    return 0


if __name__ == "__main__":
    sys.exit(main())
