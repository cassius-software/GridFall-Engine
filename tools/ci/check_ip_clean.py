#!/usr/bin/env python3
"""Read-only CI IP & trademark firewall scanner for GRIDFALL / Scorpion Venom.

Checks tracked/source/content/shader/doc text files and filenames for:
1. Forbidden reference-IP titles & franchise/publisher names.
2. Commercial firearm and tactical gear trademarks.

Distinguishes verified gameplay heat-tier mechanic wording (reported explicitly
as `allowlisted_gameplay_heat`) from forbidden film-title references.

Exit codes:
  0 - clean (0 forbidden reference-IP hits and 0 trademark hits)
  1 - forbidden hits detected
"""
from __future__ import annotations

import argparse
import json
import os
import re
import sys
from pathlib import Path

TEXT_EXTS = {
    ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx",
    ".py", ".sh", ".bat", ".cmake", ".txt", ".md", ".json", ".yaml", ".yml",
    ".cfg", ".ecs", ".rules", ".js", ".mjs", ".ts", ".html", ".css",
    ".glsl", ".vert", ".frag", ".comp", ".hlsl", ".wgsl", ".spv", ".ini",
}
SKIP_DIRS = {".git", ".agent", "build", "build_native", "build_release", "_chat_upload", "_fix_backups", "__pycache__", "node_modules"}
SKIP_FILES = {"check_ip_clean.py", "PHD_SYNTHESIS.md", "PROVENANCE_LOG.md"}

GAMEPLAY_HEAT_ALLOWLIST = re.compile(
    r"(Heat\s+(escalation|tier|tiers|is|takes|keeps|has|&|and)\b|\*\*\s*Heat\s*\*\*)",
    re.IGNORECASE,
)

# (category, label, regex, flags)
PATTERNS: list[tuple[str, str, str, int]] = [
    ("reference_ip", "Heat (film ref / title-case)", r"\bHeat\b", 0),
    ("reference_ip", "The Town", r"\bThe\s+Town\b", re.IGNORECASE),
    ("reference_ip", "Hitman 3", r"\bHitman\s*3\b", re.IGNORECASE),
    ("reference_ip", "Splinter Cell", r"\bSplinter\s+Cell\b", re.IGNORECASE),
    ("reference_ip", "Chaos Theory", r"\bChaos\s+Theory\b", re.IGNORECASE),
    ("reference_ip", "The Punisher", r"\bThe\s+Punisher\b|\bPunisher\b", re.IGNORECASE),
    ("reference_ip", "Postal 2", r"\bPostal\s*2\b", re.IGNORECASE),
    ("reference_ip", "F.E.A.R.", r"\bF\.E\.A\.R\.?\b", 0),
    ("reference_ip", "Sicario", r"\bSicario\b", re.IGNORECASE),
    ("reference_ip", "Call of Duty", r"\bCall\s+of\s+Duty\b", re.IGNORECASE),
    ("reference_ip", "Modern Warfare", r"\bModern\s+Warfare\b", re.IGNORECASE),
    ("reference_ip", "MW4", r"\bMW4\b", re.IGNORECASE),
    ("reference_ip", "Activision", r"\bActivision\b", re.IGNORECASE),
    ("reference_ip", "Hard Boiled", r"\bHard\s+Boiled\b", re.IGNORECASE),
    ("reference_ip", "Stranglehold", r"\bStranglehold\b", re.IGNORECASE),
    ("reference_ip", "John Woo", r"\bJohn\s+Woo\b", re.IGNORECASE),
    ("trademark", "Glock", r"\bGlock\b", re.IGNORECASE),
    ("trademark", "Heckler & Koch", r"\bHeckler\s*(?:&|and)\s*Koch\b|\bH&K\b", re.IGNORECASE),
    ("trademark", "SIG Sauer", r"\bSIG\s*Sauer\b", re.IGNORECASE),
    ("trademark", "Colt", r"\bColt\b", re.IGNORECASE),
    ("trademark", "Magpul", r"\bMagpul\b", re.IGNORECASE),
    ("trademark", "EOTech", r"\bEOTech\b", re.IGNORECASE),
    ("trademark", "Trijicon", r"\bTrijicon\b", re.IGNORECASE),
    ("trademark", "Crye", r"\bCrye\b", re.IGNORECASE),
]


def scan_repo(root: Path) -> tuple[list[dict], list[dict]]:
    compiled = [(cat, label, re.compile(pat, flags)) for cat, label, pat, flags in PATTERNS]
    hits: list[dict] = []
    allowlisted_heat: list[dict] = []

    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames if d not in SKIP_DIRS)
        rel_dir = Path(dirpath).relative_to(root)

        for fname in sorted(filenames):
            rel_path = (rel_dir / fname).as_posix()
            if fname in SKIP_FILES:
                continue
            for cat, label, rx in compiled:
                if rx.search(fname):
                    hits.append({
                        "file": rel_path, "line": 0, "category": cat,
                        "term": label, "match": fname, "context": "<filename>",
                    })

            fpath = Path(dirpath) / fname
            if fpath.suffix.lower() not in TEXT_EXTS and fname not in {"CMakeLists.txt"}:
                continue
            try:
                data = fpath.read_text(encoding="utf-8", errors="ignore")
            except OSError:
                continue

            for lineno, line in enumerate(data.splitlines(), start=1):
                for cat, label, rx in compiled:
                    for m in rx.finditer(line):
                        snippet = line.strip()
                        if len(snippet) > 140:
                            snippet = snippet[:137] + "..."
                        rec = {
                            "file": rel_path, "line": lineno, "category": cat,
                            "term": label, "match": m.group(0), "context": snippet,
                        }
                        if label == "Heat (film ref / title-case)" and (
                            GAMEPLAY_HEAT_ALLOWLIST.search(line)
                            or "heat_tier" in line
                            or "sim/heat.hpp" in line
                        ):
                            allowlisted_heat.append(rec)
                        else:
                            hits.append(rec)
    return hits, allowlisted_heat


def main() -> int:
    ap = argparse.ArgumentParser(description="Scan repository for forbidden IP and trademark terms.")
    ap.add_argument("--root", default=".", help="Repository root directory")
    ap.add_argument("--json", action="store_true", help="Emit JSON output")
    ap.add_argument("--max-print", type=int, default=80, help="Max text lines to print")
    args = ap.parse_args()

    root = Path(args.root).resolve()
    hits, allowlisted_heat = scan_repo(root)

    if args.json:
        print(json.dumps({
            "root": str(root),
            "forbidden_hits": len(hits),
            "allowlisted_gameplay_heat": len(allowlisted_heat),
            "hits": hits,
        }, indent=2))
        return 1 if hits else 0

    print(f"IP/TRADEMARK SCAN: {len(hits)} forbidden hits | {len(allowlisted_heat)} allow-listed gameplay Heat refs")
    if hits:
        for h in hits[: args.max_print]:
            print(f"  [{h['category']}] {h['file']}:{h['line']} ({h['term']}) -> {h['context']}")
    return 1 if hits else 0


if __name__ == "__main__":
    sys.exit(main())
