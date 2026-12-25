#!/usr/bin/env python3
# ===========================================================================
#  scripts/build_cross.py - one build driver, every target this host can reach.
#
#  A .bat file cannot make an iPhone or an Android APK: batch is Windows-only,
#  and the iOS SDK only ships inside Xcode on macOS (Apple's EULA), while
#  Android needs Google's NDK. What a build script CAN do is own the target
#  matrix, probe for whatever toolchains are actually installed, build every
#  target whose toolchain is present, and state plainly - with the install
#  command - why the rest were skipped. That is what this file does.
#
#  Usage
#    python3 scripts/build_cross.py --list                 # matrix + status
#    python3 scripts/build_cross.py --list --json          # machine readable
#    python3 scripts/build_cross.py --explain android-arm64-v8a
#    python3 scripts/build_cross.py --target linux-x86_64
#    python3 scripts/build_cross.py --all                  # everything available
#    python3 scripts/build_cross.py --all --run-selftest    # + run natively
#
#  Artifacts land in dist/<target>/ and dist/manifest.json records what was
#  built, with sizes and sha256, plus the honesty notes (see PORTABILITY.md).
#
#  Determinism note (important): the simulation is bit-reproducible for a fixed
#  (compiler, libm, arch) triple - that is what the golden-hash gate proves.
#  It is NOT bit-identical across platforms today, because the AI and vehicle
#  code call std::sin/std::cos/std::atan2 and every libm rounds them differently
#  in the last ulp. Cross-platform rollback co-op therefore needs the
#  deterministic-math layer described in docs/PORTABILITY.md section 6.
# ===========================================================================
from __future__ import annotations

import argparse
import hashlib
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "src", "main.cpp")
DIST = os.path.join(ROOT, "dist")
IS_WINDOWS = os.name == "nt"
IS_MACOS = sys.platform == "darwin"
EXE = ".exe" if IS_WINDOWS else ""


# ---------------------------------------------------------------------------
#  Target matrix
# ---------------------------------------------------------------------------
@dataclass
class Target:
    name: str
    os_name: str            # windows | linux | macos | ios | android | web | wasi
    arch: str               # x86_64 | i686 | aarch64 | armv7 | riscv64 | ...
    triple: str             # canonical LLVM triple where one exists
    artifact: str           # file name inside dist/<name>/
    families: Tuple[str, ...]  # toolchain families that can produce it, in order
    libc: str = ""          # glibc | musl | bionic | libc++ | wasi-libc
    minimum_os: str = ""    # deployment floor, documented not enforced
    note: str = ""
    extra_flags: Tuple[str, ...] = field(default_factory=tuple)


TARGETS: List[Target] = [
    # ---- Windows ---------------------------------------------------------
    Target("windows-x86_64", "windows", "x86_64", "x86_64-pc-windows-msvc",
           "gridfall_runtime.exe", ("msvc", "mingw", "clang-mingw", "zig"), "ucrt",
           "10.0", "The reference target for build.bat."),
    Target("windows-i686", "windows", "i686", "i686-pc-windows-msvc",
           "gridfall_runtime.exe", ("msvc", "mingw", "clang-mingw", "zig"), "ucrt",
           "10.0", "32-bit Windows; LLP64 so long is 32-bit - see PORTABILITY.md 4.3. "
           "SSE2 scalar maths (MSVC default; -msse2 -mfpmath=sse for GNU).",
           extra_flags=("-msse2", "-mfpmath=sse")),
    Target("windows-aarch64", "windows", "aarch64", "aarch64-pc-windows-msvc",
           "gridfall_runtime.exe", ("msvc", "mingw", "clang-mingw", "zig"), "ucrt",
           "10.0", "Windows on ARM (Snapdragon X); MSVC needs the ARM64 cross tools."),
    Target("windows-armv7", "windows", "armv7", "armv7-pc-windows-msvc",
           "gridfall_runtime.exe", ("mingw", "clang-mingw", "zig"), "ucrt",
           "10.0", "Windows on ARM32; only llvm-mingw still ships a usable CRT."),

    # ---- Linux -----------------------------------------------------------
    Target("linux-x86_64", "linux", "x86_64", "x86_64-linux-gnu",
           "gridfall_runtime", ("gcc", "clang", "zig"), "glibc", "2.31",
           "Where the 13 gates and the golden hash are pinned."),
    Target("linux-x86_64-musl", "linux", "x86_64", "x86_64-linux-musl",
           "gridfall_runtime", ("musl", "zig"), "musl", "",
           "Static-friendly Alpine target."),
    Target("linux-i686", "linux", "i686", "i686-linux-gnu",
           "gridfall_runtime", ("gcc", "clang", "zig"), "glibc", "2.31",
           "32-bit x86; built -msse2 -mfpmath=sse (x87 is refused by detmath.hpp), no AVX2.",
           extra_flags=("-msse2", "-mfpmath=sse")),
    Target("linux-aarch64", "linux", "aarch64", "aarch64-linux-gnu",
           "gridfall_runtime", ("gcc", "clang", "zig"), "glibc", "2.31",
           "Raspberry Pi 4/5 64-bit, AWS Graviton, Ampere."),
    Target("linux-armv7", "linux", "armv7", "armv7-linux-gnueabihf",
           "gridfall_runtime", ("gcc", "clang", "zig"), "glibc", "2.31",
           "Pi 2/3 32-bit, older ARM boards; soft-float VFP required."),
    Target("linux-riscv64", "linux", "riscv64", "riscv64-linux-gnu",
           "gridfall_runtime", ("gcc", "clang", "zig"), "glibc", "2.31",
           "RVA20 baseline; no vector intrinsics are used by the engine."),
    Target("linux-ppc64le", "linux", "ppc64le", "powerpc64le-linux-gnu",
           "gridfall_runtime", ("gcc", "clang"), "glibc", "2.31",
           "Little-endian POWER - hash-compatible byte order."),
    Target("linux-s390x", "linux", "s390x", "s390x-linux-gnu",
           "gridfall_runtime", ("gcc", "clang"), "glibc", "2.31",
           "Big-endian: builds and runs, but the state hash differs (PORTABILITY 4.2)."),
    Target("linux-loongarch64", "linux", "loong64", "loongarch64-linux-gnu",
           "gridfall_runtime", ("gcc", "clang"), "glibc", "2.36",
           "Loongson; needs GCC 13+ or LLVM 18+."),

    # ---- Apple -----------------------------------------------------------
    Target("macos-arm64", "macos", "aarch64", "arm64-apple-macos",
           "gridfall_runtime", ("apple", "zig"), "libc++", "12.0",
           "Apple Silicon. Frameworks need the real SDK, so zig only works for "
           "pure-stdio targets like this one."),
    Target("macos-x86_64", "macos", "x86_64", "x86_64-apple-macos",
           "gridfall_runtime", ("apple", "zig"), "libc++", "12.0",
           "Intel Mac; SSE path is taken."),
    Target("macos-universal2", "macos", "universal2", "arm64+x86_64-apple-macos",
           "gridfall_runtime", ("lipo",), "libc++", "12.0",
           "lipo-joins macos-arm64 and macos-x86_64; macOS host only."),
    Target("ios-arm64", "ios", "arm64", "arm64-apple-ios",
           "libgridfall_sim.a", ("apple-ios",), "libc++", "15.0",
           "Device. Produces a static library for an Xcode app target: a console "
           "binary with main() is not something iOS will launch. macOS + Xcode only."),
    Target("ios-simulator-arm64", "ios", "arm64", "arm64-apple-ios-simulator",
           "libgridfall_sim.a", ("apple-ios-sim",), "libc++", "15.0",
           "Apple Silicon simulator; can be run under simctl for the headless demo."),
    Target("ios-simulator-x86_64", "ios", "x86_64", "x86_64-apple-ios-simulator",
           "libgridfall_sim.a", ("apple-ios-sim",), "libc++", "15.0",
           "Intel simulator (legacy)."),

    # ---- Android ---------------------------------------------------------
    Target("android-arm64-v8a", "android", "aarch64", "aarch64-linux-android",
           "gridfall_runtime", ("ndk",), "bionic", "API 21",
           "Runs as a PIE executable via adb shell, or links into an APK."),
    Target("android-armeabi-v7a", "android", "armv7", "armv7a-linux-androideabi",
           "gridfall_runtime", ("ndk",), "bionic", "API 21",
           "Thumb-2 + Neon; NDK's 32-bit ARM ABI."),
    Target("android-x86_64", "android", "x86_64", "x86_64-linux-android",
           "gridfall_runtime", ("ndk",), "bionic", "API 21",
           "Emulator + Chromebooks; full x86-64-v2 including POPCNT."),
    Target("android-x86", "android", "i686", "i686-linux-android",
           "gridfall_runtime", ("ndk",), "bionic", "API 21",
           "32-bit emulator images only."),

    # ---- WebAssembly -----------------------------------------------------
    Target("web-wasm", "web", "wasm32", "wasm32-unknown-emscripten",
           "index.html", ("emcc",), "emscripten", "",
           "Runnable browser demo: index.html + .js + .wasm, no server needed."),
    Target("wasi-wasm32", "wasi", "wasm32", "wasm32-wasip1",
           "gridfall_runtime.wasm", ("wasi",), "wasi-libc", "",
           "Headless wasm for wasmtime/wasmer - the CI-friendly portable target."),
]


# ---------------------------------------------------------------------------
#  Toolchain probing
# ---------------------------------------------------------------------------
@dataclass
class Toolchain:
    family: str
    cc: List[str]              # argv prefix, e.g. ["aarch64-linux-gnu-g++"]
    version: str = ""
    detail: str = ""

    def describe(self) -> str:
        return f"{self.family}: {' '.join(self.cc)} ({self.version})"


def which(name: str) -> Optional[str]:
    return shutil.which(name)


def run_capture(argv: List[str], timeout: int = 60) -> str:
    try:
        out = subprocess.run(argv, capture_output=True, text=True, timeout=timeout)
        return (out.stdout or "") + (out.stderr or "")
    except Exception as exc:                       # noqa: BLE001 - probe only
        return f"<failed: {exc}>"


def first_line(text: str) -> str:
    for line in text.splitlines():
        if line.strip():
            return line.strip()
    return ""


# The architecture cl.exe emits code for, as named at the end of its banner
# ("... Version 19.xx for x64"); translated banners keep the name.
_CL_BANNER_ARCH = (("arm64", "aarch64"), ("x64", "x86_64"), ("x86", "i686"), ("arm", "armv7"))


def cl_target_arch(banner: str) -> str:
    low = banner.lower()
    for word, arch in _CL_BANNER_ARCH:
        if re.search(r"\b" + word + r"\b", low):
            return arch
    return ""


def probe_msvc(arch: str = "x86_64") -> Optional[Toolchain]:
    if not IS_WINDOWS:
        return None
    if which("cl"):
        # run_capture puts stdout ("usage: cl ...") before stderr (the banner),
        # so pick the line that names an architecture rather than the first one.
        out = run_capture(["cl"])
        banner = next((ln.strip() for ln in out.splitlines() if cl_target_arch(ln)), first_line(out))
        # A developer prompt's cl.exe builds for exactly one architecture (the
        # default "Developer Command Prompt" one is 32-bit x86), so it only
        # counts for the target it actually emits.
        if cl_target_arch(banner) != arch:
            return None
        return Toolchain("msvc", ["cl"], banner[:60], "cl on PATH")
    if arch != "x86_64":
        return None
    vswhere = os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"),
                           "Microsoft Visual Studio", "Installer", "vswhere.exe")
    if not os.path.isfile(vswhere):
        return None
    out = run_capture([vswhere, "-latest", "-products", "*",
                       "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                       "-property", "installationPath"])
    path = first_line(out)
    if not path:
        return None
    vcvars = os.path.join(path, "VC", "Auxiliary", "Build", "vcvars64.bat")
    if not os.path.isfile(vcvars):
        return None
    # cl only exists inside a vcvars environment. "build.bat cross" and
    # "build.bat list" load the x64 one before starting this driver, so cl is
    # on PATH there; run directly, start from an x64 Native Tools prompt.
    return Toolchain("msvc", ["cl"], "via vcvars64.bat", path)


def probe_prefixed(prefixes: Tuple[str, ...], suffix: str = "-g++") -> Optional[Toolchain]:
    for pre in prefixes:
        name = pre + suffix
        found = which(name)
        if found:
            return Toolchain("gcc", [found], first_line(run_capture([found, "--version"]))[:70])
    return None


def probe_clang(mac_only: bool = False) -> Optional[Toolchain]:
    if mac_only and not IS_MACOS:
        return None
    exe = which("clang++")
    if not exe:
        return None
    return Toolchain("clang", [exe], first_line(run_capture([exe, "--version"]))[:70])


def probe_zig() -> Optional[Toolchain]:
    exe = which("zig")
    if not exe:
        return None
    return Toolchain("zig", [exe, "c++"], first_line(run_capture([exe, "version"]))[:40])


def probe_musl() -> Optional[Toolchain]:
    for name in ("musl-g++", "x86_64-linux-musl-g++"):
        found = which(name)
        if found:
            return Toolchain("musl", [found], first_line(run_capture([found, "--version"]))[:70])
    return None


def ndk_root() -> Optional[str]:
    for var in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT", "ANDROID_NDK"):
        path = os.environ.get(var)
        if path and os.path.isdir(path):
            return path
    candidates = [
        os.path.expanduser("~/Android/Sdk/ndk"),
        os.path.expanduser("~/Library/Android/sdk/ndk"),
        os.path.expanduser("~/android-sdk/ndk"),
        os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk", "ndk"),
        os.path.join(os.environ.get("ProgramFiles(x86)", ""), "Android", "android-sdk", "ndk"),
        "/opt/android-ndk", "/usr/lib/android-ndk",
    ]
    for base in candidates:
        if not base or not os.path.isdir(base):
            continue
        vers = sorted((d for d in os.listdir(base) if os.path.isdir(os.path.join(base, d))),
                      key=lambda s: [int(p) if p.isdigit() else 0 for p in s.replace("r", "").split(".")],
                      reverse=True)
        for v in vers:
            if os.path.isdir(os.path.join(base, v, "toolchains", "llvm")):
                return os.path.join(base, v)
        if os.path.isdir(os.path.join(base, "toolchains", "llvm")):
            return base
    return None


def ndk_host_tag() -> str:
    if IS_WINDOWS:
        return "windows-x86_64"
    if IS_MACOS:
        return "darwin-x86_64" if platform.machine() == "x86_64" else "darwin-x86_64"
    return "linux-x86_64"


def ndk_compiler(triple: str, api: str) -> Optional[List[str]]:
    root = ndk_root()
    if not root:
        return None
    bin_dir = os.path.join(root, "toolchains", "llvm", "prebuilt", ndk_host_tag(), "bin")
    for suffix in (".cmd", "-clang++", "-clang++.exe", "-clang++"):
        cand = os.path.join(bin_dir, f"{triple}{api}-clang++{suffix}" if not suffix.startswith("-") else f"{triple}{api}{suffix}")
        if os.path.isfile(cand):
            return [cand]
    # fall back to a glob over the API level
    if os.path.isdir(bin_dir):
        for entry in sorted(os.listdir(bin_dir)):
            if entry.startswith(f"{triple}") and entry.endswith(("clang++", "clang++.exe", "clang++.cmd")):
                return [os.path.join(bin_dir, entry)]
    return None


def probe_emcc() -> Optional[Toolchain]:
    for name in ("em++", "emcc", "em++.bat", "em++"):
        found = which(name)
        if found:
            return Toolchain("emcc", [found], first_line(run_capture([found, "--version"]))[:70])
    emsdk = os.environ.get("EMSDK")
    if emsdk:
        cand = os.path.join(emsdk, "upstream", "emscripten", "em++" if not IS_WINDOWS else "em++.bat")
        if os.path.isfile(cand):
            return Toolchain("emcc", [cand], "from EMSDK", emsdk)
    return None


def probe_wasi() -> Optional[Toolchain]:
    root = os.environ.get("WASI_SDK_PATH") or os.environ.get("WASI_SDK")
    if not root:
        for guess in ("/opt/wasi-sdk", os.path.expanduser("~/wasi-sdk"),
                      os.path.expanduser("~/wasi-sdk-24.0"),
                      r"C:\wasi-sdk"):
            if os.path.isdir(guess):
                root = guess
                break
    if not root:
        return None
    exe = os.path.join(root, "bin", "clang++" + (".exe" if IS_WINDOWS else ""))
    if not os.path.isfile(exe):
        return None
    return Toolchain("wasi", [exe], first_line(run_capture([exe, "--version"]))[:70], root)


def xcrun_sdk(sdk: str) -> Optional[str]:
    if not IS_MACOS:
        return None
    path = first_line(run_capture(["xcrun", "--sdk", sdk, "--show-sdk-path"], timeout=30))
    return path if path and os.path.isdir(path) else None


def resolve(target: Target) -> Tuple[Optional[Toolchain], str]:
    """Return (toolchain, reason-if-none)."""
    for family in target.families:
        tc: Optional[Toolchain] = None
        if family == "msvc":
            tc = probe_msvc(target.arch)
        elif family == "mingw":
            tc = probe_prefixed({
                "x86_64": ("x86_64-w64-mingw32",),
                "i686": ("i686-w64-mingw32",),
                "aarch64": ("aarch64-w64-mingw32",),
                "armv7": ("armv7-w64-mingw32",),
            }.get(target.arch, ()), "-g++")
        elif family == "clang-mingw":
            tc = probe_prefixed({
                "x86_64": ("x86_64-w64-mingw32",),
                "i686": ("i686-w64-mingw32",),
                "aarch64": ("aarch64-w64-mingw32",),
                "armv7": ("armv7-w64-mingw32",),
            }.get(target.arch, ()), "-clang++")
        elif family == "gcc":
            tc = probe_prefixed(({
                "x86_64": "x86_64-linux-gnu", "i686": "i686-linux-gnu",
                "aarch64": "aarch64-linux-gnu", "armv7": "arm-linux-gnueabihf",
                "riscv64": "riscv64-linux-gnu", "ppc64le": "powerpc64le-linux-gnu",
                "s390x": "s390x-linux-gnu", "loong64": "loongarch64-linux-gnu",
            }.get(target.arch, ""),))
            # a native g++ serves the host's own linux target
            if tc is None and target.os_name == "linux" and is_native(target):
                gpp = which("g++")
                if gpp:
                    tc = Toolchain("gcc", [gpp], first_line(run_capture([gpp, "--version"]))[:70])
        elif family == "clang":
            tc = probe_clang()
        elif family == "musl":
            tc = probe_musl()
        elif family == "zig":
            tc = probe_zig()
        elif family == "ndk":
            cc = ndk_compiler({"aarch64": "aarch64-linux-android", "armv7": "armv7a-linux-androideabi",
                               "x86_64": "x86_64-linux-android", "i686": "i686-linux-android"}[target.arch],
                              "21")
            tc = Toolchain("ndk", cc, "NDK " + os.path.basename(ndk_root() or ""), ndk_root() or "") if cc else None
        elif family == "emcc":
            tc = probe_emcc()
        elif family == "wasi":
            tc = probe_wasi()
        elif family in ("apple", "apple-ios", "apple-ios-sim"):
            if not IS_MACOS:
                continue
            sdk = {"apple": "macosx", "apple-ios": "iphoneos", "apple-ios-sim": "iphonesimulator"}[family]
            sdk_path = xcrun_sdk(sdk)
            if not sdk_path:
                continue
            cc = which("clang++")
            if not cc:
                continue
            tc = Toolchain(family, [cc], "Xcode SDK " + sdk_path, sdk_path)
            tc_detail_sdk = sdk_path
            tc.detail = tc_detail_sdk
        elif family == "lipo":
            if not IS_MACOS or not which("lipo"):
                continue
            tc = Toolchain("lipo", ["lipo"], "macOS only")

        if tc:
            return tc, ""
    return None, _why_not(target)


def _why_not(target: Target) -> str:
    if target.os_name == "ios":
        return ("needs macOS + Xcode: the iOS SDK ships only inside Xcode and Apple's licence "
                "ties it to Apple hardware")
    if target.os_name == "android":
        return "needs the Android NDK (set ANDROID_NDK_HOME, or install via Android Studio / sdkmanager)"
    if target.os_name == "web":
        return "needs Emscripten (emsdk install latest && emsdk activate latest)"
    if target.os_name == "wasi":
        return "needs wasi-sdk (set WASI_SDK_PATH to the unpacked release)"
    if target.os_name == "macos":
        return "needs macOS + Xcode, or zig (zig can cross-link Mach-O for stdio-only targets)"
    if target.os_name == "windows":
        return "needs MSVC (Visual Studio C++ workload), llvm-mingw, or zig"
    return f"needs a cross compiler, e.g. {_suggest_cross(target)}"


def _suggest_cross(target: Target) -> str:
    return {
        "aarch64": "apt install g++-aarch64-linux-gnu",
        "armv7": "apt install g++-arm-linux-gnueabihf",
        "riscv64": "apt install g++-riscv64-linux-gnu",
        "ppc64le": "apt install g++-powerpc64le-linux-gnu",
        "s390x": "apt install g++-s390x-linux-gnu",
        "loong64": "apt install g++-13-loongarch64-linux-gnu",
        "i686": "apt install g++-multilib",
    }.get(target.arch, "install zig (zig cc cross-compiles many targets)")


def is_native(target: Target) -> bool:
    host_os = {"win32": "windows", "darwin": "macos", "linux": "linux"}.get(sys.platform, sys.platform)
    host_arch = platform.machine().lower()
    host_arch = {"amd64": "x86_64", "x64": "x86_64", "arm64": "aarch64",
                 "aarch64": "aarch64", "i386": "i686", "i686": "i686"}.get(host_arch, host_arch)
    tgt_arch = {"arm64": "aarch64", "loong64": "loong64"}.get(target.arch, target.arch)
    return target.os_name == host_os and tgt_arch == host_arch


# ---------------------------------------------------------------------------
#  Command lines
# ---------------------------------------------------------------------------
GNU_FLAGS = ["-std=c++20", "-O3", "-funroll-loops", "-ffp-contract=off",
             "-fno-fast-math", "-fno-exceptions", "-fno-rtti", "-Wall", "-Wextra",
             "-I", "src"]
# Same as build.bat: no exceptions in the compiler (/EHs-c-) or in the C++
# library (_HAS_EXCEPTIONS=0), static CRT, and the two system libraries cl does
# not link by default (the sources also request them with #pragma comment).
MSVC_FLAGS = ["/nologo", "/std:c++20", "/O2", "/fp:strict", "/GR-", "/EHs-c-",
              "/D_HAS_EXCEPTIONS=0", "/MT", "/W3", "/D_CRT_SECURE_NO_WARNINGS", "/I", "src"]
MSVC_LINK = ["/link", "/SUBSYSTEM:CONSOLE", "user32.lib", "shell32.lib"]


def command_for(target: Target, tc: Toolchain, outdir: str) -> Tuple[List[str], str, bool]:
    """Return (argv, artifact path, is_library)."""
    os.makedirs(outdir, exist_ok=True)
    out = os.path.join(outdir, target.artifact)

    if tc.family == "msvc":
        # probe_msvc only hands out a cl.exe whose banner matches target.arch, so
        # one command line serves every architecture.
        argv = tc.cc + MSVC_FLAGS + [f"/Fe{out}", SRC] + MSVC_LINK
        return argv, out, False

    if tc.family in ("emcc",):
        argv = tc.cc + GNU_FLAGS + ["-sALLOW_MEMORY_GROWTH=1", "-sSTACK_SIZE=8388608",
                                    "-sEXIT_RUNTIME=1", "-sTOTAL_MEMORY=67108864",
                                    "-o", out, SRC]
        return argv, out, False

    if tc.family == "wasi":
        sysroot = os.path.join(tc.detail, "share", "wasi-sysroot")
        argv = tc.cc + ["--target=wasm32-wasip1", "--sysroot", sysroot] + GNU_FLAGS + \
               ["-mexec-model=command", "-o", out, SRC]
        return argv, out, False

    if tc.family == "zig":
        zig_target = {
            ("linux", "x86_64"): "x86_64-linux-gnu",
            ("linux", "aarch64"): "aarch64-linux-gnu",
            ("linux", "i686"): "x86-linux-gnu",
            ("linux", "armv7"): "arm-linux-gnueabihf",
            ("linux", "riscv64"): "riscv64-linux-gnu",
            ("windows", "x86_64"): "x86_64-windows-gnu",
            ("windows", "i686"): "x86-windows-gnu",
            ("windows", "aarch64"): "aarch64-windows-gnu",
            ("macos", "aarch64"): "aarch64-macos",
            ("macos", "x86_64"): "x86_64-macos",
        }.get((target.os_name, target.arch))
        if target.libc == "musl":
            zig_target = zig_target.replace("-gnu", "-musl") if zig_target else zig_target
        if not zig_target:
            raise RuntimeError(f"zig has no built-in libc data for {target.name}")
        argv = tc.cc + ["-target", zig_target] + GNU_FLAGS + list(target.extra_flags) + ["-o", out, SRC]
        return argv, out, False

    if tc.family in ("apple", "apple-ios", "apple-ios-sim"):
        sdk_path = tc.detail
        arch = "-arch arm64" if target.arch == "arm64" else "-arch x86_64"
        minflag = {"macos": "-mmacosx-version-min=12.0",
                   "ios": "-mios-version-min=15.0"}[target.os_name]
        if target.os_name == "ios":
            # No launchable console binary on iOS: emit an archive an Xcode app links.
            obj = os.path.join(outdir, "main_ios.o")
            argv = tc.cc + ["-std=c++20", "-O3", "-ffp-contract=off", "-fno-fast-math",
                            "-fno-exceptions", "-fno-rtti", "-I", "src",
                            "-isysroot", sdk_path, arch, minflag,
                            "-c", SRC, "-o", obj]
            return argv + ["&&", "libtool", "-static", "-o", out, obj], out, True
        argv = tc.cc + ["-std=c++20", "-O3", "-ffp-contract=off", "-fno-fast-math",
                        "-fno-exceptions", "-fno-rtti", "-I", "src",
                        "-isysroot", sdk_path, arch, minflag, "-o", out, SRC]
        return argv, out, False

    if tc.family == "lipo":
        arm = os.path.join(DIST, "macos-arm64", "gridfall_runtime")
        x86 = os.path.join(DIST, "macos-x86_64", "gridfall_runtime")
        return ["lipo", "-create", arm, x86, "-output", out], out, False

    # gcc / clang / musl / ndk
    extra = list(target.extra_flags)
    if tc.family == "ndk":
        extra += ["-fPIE", "-pie", "-static-libstdc++"]
    argv = tc.cc + GNU_FLAGS + extra
    if tc.family == "clang" and not is_native(target):
        argv = tc.cc + ["--target=" + target.triple] + GNU_FLAGS + extra
    return argv + ["-o", out, SRC], out, False


def sha256_of(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


# ---------------------------------------------------------------------------
#  Commands
# ---------------------------------------------------------------------------
def cmd_list(as_json: bool) -> int:
    rows = []
    for t in TARGETS:
        tc, why = resolve(t)
        rows.append({
            "target": t.name, "os": t.os_name, "arch": t.arch, "triple": t.triple,
            "libc": t.libc, "min_os": t.minimum_os, "artifact": t.artifact,
            "toolchain": tc.describe() if tc else None, "available": tc is not None,
            "why_not": why, "native": is_native(t), "note": t.note,
        })
    if as_json:
        print(json.dumps({"host": host_id(), "targets": rows}, indent=2))
        return 0

    print(f"host: {host_id()}")
    print(f"{'target':<24}{'triple':<32}{'status'}")
    print("-" * 96)
    ok = 0
    for r in rows:
        mark = "OK   " if r["available"] else "  -- "
        if r["available"]:
            ok += 1
        native = " (native)" if r["native"] else ""
        print(f"{r['target']:<24}{r['triple']:<32}{mark}{r['toolchain'] or r['why_not']}{native}")
    print("-" * 96)
    print(f"{ok}/{len(rows)} targets buildable with the toolchains on this machine.")
    missing = [r for r in rows if not r["available"]]
    if missing:
        print("\ninstall hints for the rest:")
        for r in missing:
            print(f"  {r['target']:<24} {r['why_not']}")
    return 0


def host_id() -> str:
    return f"{sys.platform}-{platform.machine()} · python {platform.python_version()} · {platform.platform()}"


def cmd_explain(name: str) -> int:
    t = next((x for x in TARGETS if x.name == name), None)
    if not t:
        print(f"unknown target '{name}'. known: {', '.join(x.name for x in TARGETS)}")
        return 2
    tc, why = resolve(t)
    print(f"target      : {t.name}  ({t.os_name}/{t.arch}, {t.triple}, {t.libc}, floor {t.minimum_os})")
    print(f"artifact    : dist/{t.name}/{t.artifact}")
    print(f"note        : {t.note}")
    if not tc:
        print(f"toolchain   : MISSING - {why}")
        return 1
    argv, out, is_lib = command_for(t, tc, os.path.join(DIST, t.name))
    print(f"toolchain   : {tc.describe()}")
    print(f"command     : {' '.join(argv)}")
    print(f"output      : {out}{'  (static library)' if is_lib else ''}")
    return 0


def cmd_build(names: List[str], run_selftest: bool, keep_going: bool) -> int:
    results = []
    built = 0
    for name in names:
        t = next((x for x in TARGETS if x.name == name), None)
        if not t:
            print(f"[skip] unknown target '{name}'")
            if not keep_going:
                return 2
            continue
        tc, why = resolve(t)
        if not tc:
            print(f"[skip] {t.name:<24} {why}")
            results.append({"target": t.name, "status": "skipped", "reason": why})
            if not keep_going:
                return 1
            continue
        outdir = os.path.join(DIST, t.name)
        try:
            argv, out, is_lib = command_for(t, tc, outdir)
        except RuntimeError as exc:
            print(f"[skip] {t.name:<24} {exc}")
            results.append({"target": t.name, "status": "skipped", "reason": str(exc)})
            continue

        if "&&" in argv:
            # the one composite (iOS: compile then libtool)
            split = argv.index("&&")
            steps = [argv[:split], argv[split + 1:]]
        else:
            steps = [argv]
        print(f"[build] {t.name:<24} {tc.describe()}")
        ok = True
        output = ""
        for step in steps:
            proc = subprocess.run(step, cwd=ROOT, capture_output=True, text=True)
            output += proc.stdout + proc.stderr
            if proc.returncode != 0:
                ok = False
                print(f"[fail] {t.name}: {' '.join(step[:3])} ... exit {proc.returncode}")
                print("\n".join(output.strip().splitlines()[-12:]))
                break
        if not ok:
            results.append({"target": t.name, "status": "failed",
                            "reason": output.strip().splitlines()[-1] if output.strip() else "unknown"})
            if not keep_going:
                return 1
            continue

        built += 1
        entry = {"target": t.name, "status": "built", "artifact": out,
                 "bytes": os.path.getsize(out) if os.path.exists(out) else 0,
                 "sha256": sha256_of(out) if os.path.exists(out) else "",
                 "toolchain": tc.describe(), "triple": t.triple, "library": is_lib}
        # the runtime reads content/ relative to the cwd, so stage it beside the exe
        if not is_lib and t.os_name in ("windows", "linux", "macos", "android"):
            if not stage_content(outdir):
                print(f"[fail] {t.name}: staged content is missing the mission bytecode - dist is not bootable")
                entry["status"] = "failed"
                entry["reason"] = "content missing: content/missions/bin/m1_rainline_infiltration.gmb"
                entry["selftest"] = "not run (content broken)"
                results.append(entry)
                built -= 1
                continue
            # the 3D game is a generated artifact: pack it into the dist (native targets),
            # same contract as build.bat dist - honest fail-soft, never faked
            if is_native(t) and not is_lib:
                studio, studio_detail = pack_studio_for_dist(t, outdir, out)
                entry["studio"] = "packed" if studio == "packed" else f"not packed: {studio_detail}"
                if studio != "packed":
                    print(f"[note ] {t.name}: 3D studio not packed ({studio_detail})")
        if run_selftest and is_native(t) and not is_lib:
            proc = subprocess.run([out, "--selftest"], cwd=ROOT, capture_output=True, text=True)
            entry["selftest"] = "pass" if proc.returncode == 0 else "fail"
            tail = [ln for ln in (proc.stdout + proc.stderr).splitlines() if "SELFTEST" in ln]
            print(f"[run  ] {t.name}: {'; '.join(tail) or 'no output'}")
        print(f"[ ok  ] {t.name:<24} -> {os.path.relpath(out, ROOT)} "
              f"({entry['bytes']} bytes)")
        if entry.get("studio") == "packed":
            file_size = os.path.getsize(os.path.join(outdir, "viewer", "grided_studio.html"))
            print(f"    [studio] {os.path.relpath(os.path.join(outdir, 'viewer', 'grided_studio.html'), ROOT)} "
                  f"({file_size // 1024} KiB)")
        results.append(entry)

    manifest = {
        "host": host_id(),
        "generated_by": "scripts/build_cross.py",
        "sim_version": "gridfall M2",
        "golden_state_hash": open(os.path.join(ROOT, "content", "golden", "rainline.hash"),
                                  encoding="utf-8").read().strip(),
        "detmath_lock_hash": open(os.path.join(ROOT, "content", "golden", "detmath.hash"),
                                  encoding="utf-8").read().strip(),
        "determinism": ("since WS-1 the state hash is identical on every IEEE-754 binary32 target "
                        "without x87 excess precision (gridfall::detmath replaces libm trig). "
                        "Executed by gate 20 on GCC/Clang x86-64 glibc, musl, i686-SSE and "
                        "wasm32-wasi; AArch64, MSVC and big-endian are built but not yet executed "
                        "here - see docs/PORTABILITY.md section 4."),
        "results": results,
    }
    os.makedirs(DIST, exist_ok=True)
    with open(os.path.join(DIST, "manifest.json"), "w", encoding="utf-8") as fh:
        json.dump(manifest, fh, indent=2)
    print(f"\n{built} target(s) built. manifest: dist/manifest.json")
    return 0 if built or not results else 1


def pack_studio_for_dist(t: Target, outdir: str, exe: str):
    """Pack the 3D game (viewer/grided_studio.html) into the dist. Same inputs as
    build.bat play/dist: the studio template + a boot trace + art + wasm. Never
    fabricates - anything missing is reported as not packed. The trace comes
    from the staged exe's own --demo run on native targets (proof the staged
    content boots), else the repo's build/trace_rainline.json, else nothing.
    Returns (status, detail): status is "packed" or "not packed"."""
    studio_src = os.path.join(ROOT, "viewer", "studio", "index.html")
    if not os.path.isfile(studio_src):
        return "not packed", "viewer/studio/index.html missing"
    wasm = os.path.join(ROOT, "viewer", "sim", "gridfall_sim.wasm")
    wsim = os.path.join(ROOT, "viewer", "sim", "gridfall_sim.json")
    lock = os.path.join(ROOT, "content", "art", "art.lock.json")
    if not (os.path.isfile(wasm) and os.path.isfile(wsim) and os.path.isfile(lock)):
        return "not packed", "art/wasm not built (run tools/assets/build_placeholders.py + scripts/build_wasm.sh)"
    out = os.path.join(outdir, "viewer", "grided_studio.html")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    trace = None
    staged_trace = os.path.join(outdir, "build", "trace_rainline.json")
    if is_native(t) and os.path.isfile(exe):
        try:
            subprocess.run([exe, "--demo"], cwd=outdir, capture_output=True, text=True, timeout=180)
        except Exception:
            pass
        if os.path.isfile(staged_trace):
            trace = staged_trace
    if not trace:
        repo_trace = os.path.join(ROOT, "build", "trace_rainline.json")
        if os.path.isfile(repo_trace):
            trace = repo_trace
    if not trace:
        return "not packed", "no boot trace (the demo could not run)"
    proc = subprocess.run([sys.executable, os.path.join(ROOT, "scripts", "pack_viewer.py"),
                           "--trace", trace, "--template", studio_src,
                           "--brain", os.path.join(ROOT, "content", "data", "ai_concepts.weights"),
                           "--out", out],
                          cwd=ROOT, capture_output=True, text=True)
    if proc.returncode != 0 or not os.path.isfile(out):
        detail = (proc.stderr or proc.stdout or "pack failed").strip()
        detail = detail.splitlines()[-1] if detail else "pack failed"
        return "not packed", detail
    return "packed", ""


def stage_content(outdir: str) -> bool:
    """Copy content/ beside the exe. Returns True when the staged tree can boot
    (i.e. it carries the mission bytecode); False otherwise - a dist without the
    mission ships a demo that boots to zero agents, so it must not count as built."""
    src = os.path.join(ROOT, "content")
    dst = os.path.join(outdir, "content")
    if not os.path.isdir(src) or os.path.isdir(dst):
        return os.path.isfile(os.path.join(dst, "missions", "bin", "m1_rainline_infiltration.gmb"))
    shutil.copytree(src, dst, ignore=shutil.ignore_patterns("*.o", "obj"))
    return os.path.isfile(os.path.join(dst, "missions", "bin", "m1_rainline_infiltration.gmb"))


def main(argv: Optional[List[str]] = None) -> int:
    ap = argparse.ArgumentParser(
        description="Cross-platform build driver for GRIDFALL (see docs/PORTABILITY.md)")
    ap.add_argument("--list", action="store_true", help="show the target matrix and toolchain status")
    ap.add_argument("--json", action="store_true", help="machine-readable output")
    ap.add_argument("--explain", metavar="TARGET", help="show the exact command for one target")
    ap.add_argument("--target", action="append", default=[], metavar="TARGET",
                    help="build one target (repeatable)")
    ap.add_argument("--all", action="store_true", help="build every target this host can reach")
    ap.add_argument("--run-selftest", action="store_true", help="run --selftest for native targets")
    ap.add_argument("--keep-going", action="store_true", default=True,
                    help="continue after a target fails (default)")
    ap.add_argument("--stop-on-error", dest="keep_going", action="store_false")
    args = ap.parse_args(argv)

    if args.list or (not args.target and not args.all and not args.explain):
        return cmd_list(args.json)
    if args.explain:
        return cmd_explain(args.explain)

    names = args.target if args.target else [t.name for t in TARGETS]
    return cmd_build(names, args.run_selftest, args.keep_going)


if __name__ == "__main__":
    sys.exit(main())
