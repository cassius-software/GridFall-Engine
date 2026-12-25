#!/usr/bin/env python3
# ===========================================================================
#  tools/ci/check_win_imports.py - cl.exe's link line covers every Win32 import
#
#  MinGW and zig link user32, shell32, advapi32 and friends by default, so the
#  Windows cross-compile in gate 21 links even when cl.exe would not: cl links
#  only kernel32 and the C runtime unless it is told otherwise. That gap once
#  reached a player as twelve LNK2019 errors on the Raw Input calls. This check
#  closes it without needing MSVC:
#
#    1. read the import references (__imp_<name>) of a COFF object of
#       src/main.cpp compiled for x86_64-windows (argument 1);
#    2. find the import library that provides each one, from the mingw-w64
#       .def files that ship with zig (argument 2: <zig>/lib/libc/mingw);
#    3. every library outside cl's defaults (kernel32 and the CRT) must be
#       requested three ways: a #pragma comment(lib, ...) under src/ (so every
#       MSVC route links it), build.bat's LINKER line, and CMakeLists.txt's
#       target_link_libraries(gridfall_runtime ...) for WIN32.
#
#  Usage: python3 tools/ci/check_win_imports.py main.obj <zig>/lib/libc/mingw
#  Exit 0 = covered, 1 = a library is missing (named in the output).
# ===========================================================================
from __future__ import annotations

import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# cl.exe links these without being asked: kernel32 through the CRT's
# /DEFAULTLIB records, and the CRT itself (/MT: libcmt, libucrt, libvcruntime,
# libcpmt, oldnames). mingw-w64 spells the CRT as msvcrt / ucrt / api-ms-win-crt-*.
DEFAULT_LIBS = {"kernel32"}
CRT_LIB = re.compile(r"^(msvcrt.*|ucrt.*|ucrtbase.*|api-ms-win-crt-.*|msvcr\d+.*|vcruntime\d*.*|crtdll)$")
# Umbrella and API-set libraries also export the classic functions; a real
# import library (user32, shell32, ...) is the one a link line names.
UMBRELLA = re.compile(r"^(api-ms-win-.*|ext-ms-win-.*|onecore.*|mincore.*|windowsapp.*|kernelbase)$")
# Kernel-mode import libraries share names with ntdll; a user-mode program never links them.
KERNEL_MODE = {"ntoskrnl", "hal", "ksecdd"}


def coff_imports(path: str) -> list[str]:
    """Names X for every undefined external __imp_X in a COFF object (regular or bigobj)."""
    data = open(path, "rb").read()
    if len(data) >= 56 and data[0:4] == b"\x00\x00\xff\xff":
        # ANON_OBJECT_HEADER_BIGOBJ: sig1, sig2, version, machine, timestamp,
        # class id (16), size of data, flags, metadata size/offset, sections,
        # symbol table pointer, symbol count.
        sym_ptr, nsyms = struct.unpack_from("<II", data, 48)
        rec, sect_fmt = 20, "<i"
    else:
        _machine, _nsect, _ts, sym_ptr, nsyms = struct.unpack_from("<HHIII", data, 0)
        rec, sect_fmt = 18, "<h"
    strtab = sym_ptr + nsyms * rec
    names: list[str] = []
    i = 0
    while i < nsyms:
        off = sym_ptr + i * rec
        raw = data[off:off + 8]
        if raw[:4] == b"\x00\x00\x00\x00":
            (soff,) = struct.unpack_from("<I", raw, 4)
            end = data.index(b"\x00", strtab + soff)
            name = data[strtab + soff:end].decode("latin-1")
        else:
            name = raw.rstrip(b"\x00").decode("latin-1")
        (value,) = struct.unpack_from("<I", data, off + 8)
        (section,) = struct.unpack_from(sect_fmt, data, off + 12)
        storage = data[off + rec - 2]
        naux = data[off + rec - 1]
        if section == 0 and value == 0 and storage == 2 and name.startswith("__imp_"):
            # x64: __imp_Name ; x86: __imp__Name@N
            n = name[len("__imp_"):]
            n = re.sub(r"@\d+$", "", n)
            names.append(n)
        i += 1 + naux
    return sorted(set(names))


# .def.in lines may wrap a name in an architecture macro: F64(x), F_X64(x), F_I386(x) ...
DEF_NAME = re.compile(r"^\s*(?:F(?:_[A-Z0-9_]+|\d+)\()?\s*([A-Za-z_?$][\w@?$.]*)")


def def_exports(mingw: str) -> dict[str, set[str]]:
    """symbol -> set of import libraries (lower-case stems) exporting it."""
    provides: dict[str, set[str]] = {}
    for sub in ("lib-common", "lib64"):
        d = os.path.join(mingw, sub)
        if not os.path.isdir(d):
            continue
        for fn in os.listdir(d):
            low = fn.lower()
            if low.endswith(".def.in"):
                lib = low[:-len(".def.in")]
            elif low.endswith(".def"):
                lib = low[:-len(".def")]
            else:
                continue
            in_exports = False
            for line in open(os.path.join(d, fn), encoding="latin-1"):
                s = line.split(";", 1)[0].strip()
                if not s or s.startswith("#"):
                    continue
                head = s.split()[0].upper()
                if head in ("LIBRARY", "NAME"):
                    continue
                if head == "EXPORTS":
                    in_exports = True
                    continue
                if not in_exports:
                    continue
                m = DEF_NAME.match(s)
                if not m:
                    continue
                sym = m.group(1).split("=", 1)[0]
                sym = re.sub(r"@\d+$", "", sym)
                provides.setdefault(sym, set()).add(lib)
    return provides


def pragma_libs() -> set[str]:
    libs: set[str] = set()
    pat = re.compile(r'#\s*pragma\s+comment\s*\(\s*lib\s*,\s*"([^"]+)"\s*\)')
    for dirpath, _dirs, files in os.walk(os.path.join(ROOT, "src")):
        for fn in files:
            if fn.endswith((".hpp", ".h", ".cpp")):
                for m in pat.finditer(open(os.path.join(dirpath, fn), encoding="utf-8", errors="replace").read()):
                    libs.add(re.sub(r"\.lib$", "", m.group(1).lower()))
    return libs


def bat_libs() -> set[str]:
    text = open(os.path.join(ROOT, "build.bat"), encoding="latin-1").read()
    m = re.search(r'^set "LINKER=([^"]*)"', text, re.M)
    return {re.sub(r"\.lib$", "", t.lower()) for t in (m.group(1).split() if m else []) if t.lower().endswith(".lib")}


def cmake_libs() -> set[str]:
    text = open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8").read()
    libs: set[str] = set()
    for m in re.finditer(r"target_link_libraries\(\s*gridfall_runtime\s+PRIVATE\s+([^)]*)\)", text):
        libs.update(t.lower() for t in m.group(1).split())
    return libs


def main(argv: list[str]) -> int:
    if len(argv) != 3:
        print(__doc__ or "usage: check_win_imports.py main.obj <zig>/lib/libc/mingw")
        return 1
    imports = coff_imports(argv[1])
    provides = def_exports(argv[2])
    if not imports:
        print("FAIL no __imp_ references found - is this an x86_64-windows COFF object?")
        return 1
    if not provides:
        print(f"FAIL no mingw-w64 .def files under {argv[2]}")
        return 1

    have_pragma, have_bat, have_cmake = pragma_libs(), bat_libs(), cmake_libs()
    need: dict[str, list[str]] = {}
    unknown: list[str] = []
    dlls: set[str] = set()
    alts: dict[str, set[str]] = {}
    for sym in imports:
        libs = provides.get(sym, set())
        if not libs:
            unknown.append(sym)
            continue
        if libs & DEFAULT_LIBS:
            dlls.add("kernel32")
            continue
        if any(CRT_LIB.match(l) for l in libs):
            dlls.add("crt")
            continue
        real = sorted(l for l in libs if not UMBRELLA.match(l) and l not in KERNEL_MODE) or sorted(libs)
        # Several import libraries can export one name (CommandLineToArgvW is in
        # shell32 and shcore): any candidate that is requested everywhere covers
        # it; otherwise report the first and list the others.
        key = next((l for l in real if l in have_pragma and l in have_bat and l in have_cmake), real[0])
        need.setdefault(key, []).append(sym)
        alts.setdefault(key, set()).update(l for l in real if l != key)
        dlls.add(key)

    fails: list[str] = []
    if unknown:
        fails.append("no import library found for: " + ", ".join(unknown))
    for lib, syms in sorted(need.items()):
        where = []
        if lib not in have_pragma:
            where.append("a #pragma comment(lib, \"%s.lib\") under src/" % lib)
        if lib not in have_bat:
            where.append("build.bat's LINKER line")
        if lib not in have_cmake:
            where.append("CMakeLists.txt target_link_libraries(gridfall_runtime ...)")
        if where:
            other = f" (also exported by {', '.join(sorted(alts[lib]))})" if alts.get(lib) else ""
            fails.append(f"{lib}.lib ({', '.join(syms[:4])}{', ...' if len(syms) > 4 else ''}){other} is missing from "
                         + "; ".join(where))
    if fails:
        for f in fails:
            print("FAIL " + f)
        return 1
    extra = ", ".join(f"{lib} ({len(s)})" for lib, s in sorted(need.items())) or "none"
    print(f"ok   MSVC link line covers all {len(imports)} Win32/CRT imports of the runtime; "
          f"beyond kernel32 + CRT it needs {extra}, each requested by #pragma comment, build.bat and CMake")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
