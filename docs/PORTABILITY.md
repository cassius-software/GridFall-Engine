# PORTABILITY — how far GRIDFALL actually builds, and where it stops

**Date:** 2026-10-27 · **Driver:** `scripts/build_cross.py` · **Windows entry point:** `build.bat`
**Claim policy:** every row below is either *probed by the driver on your machine* (`build.bat list`)
or *marked as a hardware/SDK/legal limit*. Nothing here is aspirational prose.

---

## 0. The short answer

A `.bat` file is a Windows batch script. It runs only inside `cmd.exe`, and it cannot produce an
iPhone build, an Android APK, or a macOS binary by itself — not because a script is lazy, but because
the toolchains are not there:

| You want | What actually produces it | Can a Windows `.bat` do it alone? |
|---|---|---|
| Windows x64 / x86 / ARM64 / ARM32 | MSVC `cl`, MinGW-w64, llvm-mingw, or `zig c++` | **Yes** |
| Linux (11 archs) | cross `g++`, clang `--target`, or `zig c++` | **Yes, via those cross toolchains** |
| macOS (arm64, x86_64, universal2) | Xcode or `zig c++` (stdio-only code links fine) | **Partly** — zig yes, Xcode no (macOS only) |
| iOS device + simulator | Xcode, on macOS, licence-bound | **No** — Apple's SDK ships only inside Xcode, and the Xcode licence restricts it to Apple-branded hardware |
| Android (4 ABIs) | Google's NDK (Windows/macOS/Linux host) | **Yes, if the NDK is installed** |
| Browser WebAssembly | Emscripten | **Yes** |
| Headless wasm (`wasmtime`) | wasi-sdk | **Yes** |

So the honest architecture is: **`build.bat` owns Windows, and delegates the whole target matrix to
`scripts/build_cross.py`**, which probes the machine, builds every target whose toolchain exists,
and prints the install command for every target whose toolchain does not.

```
build.bat                       # Windows exe, MSVC/MinGW, + boot self-test   (unchanged)
build.bat list                  # 25 targets, status on this PC
build.bat cross --all           # build everything reachable into dist\
build.bat cross --explain ios-arm64
```

`dist/manifest.json` records every artifact with its size and sha256, the toolchain string, and the
determinism caveat from §6 (below) verbatim, so a build can never quietly claim more than it proves.

---

## 1. The target matrix (25 targets)

`python3 scripts/build_cross.py --list` prints this table with live status. Families, with the
toolchain the driver looks for and the flags it passes:

### Windows — 4 targets
`windows-x86_64`, `windows-i686`, `windows-aarch64`, `windows-armv7`
Producers: **MSVC** (`cl`, `/std:c++20 /O2 /fp:strict /GR- /EHs-c- /D_HAS_EXCEPTIONS=0 /MT`, linked with
`user32.lib shell32.lib`; a `cl` on PATH only counts for the architecture its banner names), **MinGW-w64 g++**
(`x86_64-w64-mingw32-g++` …), **llvm-mingw** (`*-w64-mingw32-clang++`, current release
`20261020` with LLVM 23.1.4 [^llvmm] — the only remaining route to ARM32 Windows), or **`zig c++`**.
ARM64 needs the *ARM64 cross tools* component in the Visual Studio installer; ARM32 needs
llvm-mingw because Microsoft has no 32-bit ARM C++ target worth shipping.

### Linux — 11 targets
`x86_64` (glibc), `x86_64-musl`, `i686`, `aarch64`, `armv7` (gnueabihf), `riscv64`, `ppc64le`,
`s390x`, `loongarch64`.
Producers: `aarch64-linux-gnu-g++`-style cross compilers (Debian/Ubuntu packages), clang
`--target=`, `musl-g++`, or `zig c++` (which carries libc data for glibc and musl targets, so it can
cross-link these from any host). The engine needs **no** OS calls beyond `stdio` and `std::chrono`
in `main.cpp`, no threads, no `unistd.h`, no `dlopen` — so every Linux arch is a genuine target, not
a theoretical one.
`s390x` is **big-endian**: it builds and runs, but see §4.2 — the state hash differs.

### Apple — 5 targets
`macos-arm64`, `macos-x86_64`, `macos-universal2` (via `lipo`), `ios-arm64`,
`ios-simulator-arm64`/`x86_64`.
Producers: `xcrun --sdk macosx|iphoneos|iphonesimulator clang++` — i.e. **macOS only** — or
`zig c++ -target aarch64-macos` for the stdio-only Mach-O binaries (zig ships its own `libSystem.tbd`
stub, which is enough for `printf`/`fopen` but *not* for frameworks; that is fine here, and it is
exactly the boundary that makes "zig can do macOS" true for this codebase and false for a GUI app).
**iOS is different**: the driver emits `libgridfall_sim.a` — a static library — not an app, because a
console binary with `main()` is not something iOS will launch. Shipping that library requires an
Xcode app target, `codesign`, and (since **28 April 2026**) a build made with **Xcode 26 / the iOS 26
SDK** for anything uploaded to App Store Connect [^appstore][^xcode26]. Apple's Xcode licence limits
the SDK to Apple-branded hardware [^eula], which is why "cross-compile iOS from Windows" is not on the
matrix at all rather than being a "missing feature".

### Android — 4 targets
`android-arm64-v8a`, `android-armeabi-v7a`, `android-x86_64`, `android-x86`.
Producer: the **Android NDK**, current stable **r29 (29.0.14206865, Oct 2025)**, with r30 queued as
the next LTS [^ndk]. The driver finds it through `ANDROID_NDK_HOME`/`ANDROID_NDK_ROOT` or the usual
SDK locations, and calls the per-ABI clang wrappers (`aarch64-linux-android21-clang++`). Output is a
**PIE executable**: `adb push dist/android-arm64-v8a content …` then `adb shell ./gridfall_runtime
--demo` genuinely runs the headless simulation on a phone. An APK wrapper is a packaging job
(Gradle + a `NativeActivity`), not a compiler job, and is not part of M2.
`riscv64` exists in the NDK sysroot but is explicitly **not a supported Android ABI** yet [^abis].

### WebAssembly — 2 targets
`web-wasm` (**Emscripten**, current release 6.0.13, Oct 2026 [^emcc]) → `index.html` + `.js` + `.wasm`,
runnable from the filesystem with no server; `wasi-wasm32` (**wasi-sdk**, `--target=wasm32-wasip1`,
wasi-sdk 27/34 era [^wasi]) → a single `.wasm` for `wasmtime run`. The wasm target is the honest
"portable CI" story: one binary, deterministic-ish, no OS.

---

## 2. CPUs

| Family | Status | Notes |
|---|---|---|
| x86-64 (Intel/AMD) | **first class** | SSE2 path (`simd_branchless.hpp`), AVX2 only when `__AVX2__`; `POPCNT` via `std::popcount` |
| x86 32-bit | supported | SSE2 path taken on MSVC only if `_M_IX86` is defined — see §4.4 |
| ARM64 / AArch64 | supported | no intrinsics used; portable scalar path |
| ARMv7 | supported | soft-float VFP; the SSE guard correctly falls through |
| RISC-V 64 | supported | RVA20; no vector extensions in the engine |
| POWER8+ (ppc64le) | supported | little-endian, hash-compatible |
| s390x (big-endian) | builds & runs | hash differs, §4.2 |
| LoongArch64 | supported | needs GCC 13+ / LLVM 18+ |
| WASM32 | supported | no `long double`, no 64-bit `intptr` |

The engine never uses `long double`, `__int128`, VLAs, or compiler builtins — verified with
`-pedantic -Wvla -fsyntax-only` on the whole TU. That is *why* the arch list can be this wide.

## 3. GPUs

The simulation is CPU-only by design (headless, deterministic). The only GPU code in the repo is the
offline studio viewer, which is **WebGL2** — the widest-reach GPU API in existence (every
Windows/macOS/Linux/Android/iOS browser, including iOS Safari and Android WebView). A *native*
renderer would need RHI backends, and the portability answer for 2026 is:

| Backend | Reaches | Note |
|---|---|---|
| **WebGL2** (shipped) | everything with a browser | the studio viewer; verified headlessly only |
| **WebGPU** | Win/Mac/iOS/Android/ChromeOS/Linux via Dawn/wgpu | the sane "one backend, all GPUs" native target |
| **Vulkan 1.3** | Windows, Linux, Android | on Apple via **MoltenVK** (Vulkan 1.4 functionality on Metal; floor macOS 12 / iOS 15) [^moltenvk]; Khronos deprecated MoltenVK on 2026-10-13 in favour of **KosmicKrisp** for Apple Silicon on macOS 26+, while MoltenVK remains the iOS + Intel-Mac path [^lunarg] |
| **D3D12** | Windows / Xbox | |
| **Metal** | Apple only | bypasses MoltenVK's gaps; one more backend to maintain |
| CUDA / HIP / OpenCL / Mantle / Metal-2-era GL | — | **not** targets: no console/consumer GPU story, and the sim is CPU-side anyway |

No GPU claim is made for the runtime: `STATUS.md` says the renderer does not exist, and this file
does not soften that.

## 4. What breaks, concretely (found by reading the source, not by guessing)

### 4.1 Transcendentals no longer make the state hash compiler-specific (fixed in WS-1)
`std::sin`, `std::cos`, `std::atan2` used to be called in gameplay paths — `simulation.hpp` (aim basis,
vehicle heading), `agent_ai.hpp` (flank target, facing), `vehicles.hpp` (hover, heading),
`simd_branchless.hpp` (`quat_from_yaw`) and the demo bot in `main.cpp`. Each libm rounds those
differently in the last ulp, and this was not hypothetical: the M2 golden `728108a0dfaee7aa` (GCC 14 +
its glibc) did not reproduce on a GCC 13 / glibc 2.39 machine at all — the scripted demo even took a
different branch and failed its radio-interrupt objective.

**Fix:** `src/core/detmath.hpp`. Branchless, FMA-free minimax polynomials (coefficients from our own
Remez fitter, `tools/detmath/fit_minimax.py`), a 4-part Cody-Waite reduction, integer-mask quadrant
and sign handling, IEEE signed-zero/axis/inf conventions for `atan2`. Only correctly-rounded binary32
`+ - * /` are used, so the result is the same on every IEEE platform without x87 excess precision.
Measured: sin/cos 0.78 ulp on the reduced range, ≤ 2.5 ulp for |x| ≤ 6434; atan2 ≤ 2.12 ulp.
The "no x87" precondition is enforced: `detmath.hpp` `#error`s when `FLT_EVAL_METHOD > 0` or a 32-bit x86
build lacks SSE maths, and every i686 target in `build_cross.py`, `build.bat` and CMake passes
`-msse2 -mfpmath=sse`.

**Evidence (gate 20, `tools/ci/check_detmath.sh`):** the 2.4 M-output lock sweep hashes to
`86b3b79785980c8d` and the Rainline demo to its golden hash (`content/golden/rainline.hash`, `6f92587af354d2f4` after WS-5, unchanged by WS-6 since sound is never hashed) under GCC 13 and Clang 18 at `-O0`,
`-O2`, `-O3 -mavx2 -mfma`, a **static musl** build, an **i686 (SSE)** build and a **wasm32-wasi** build run
under wasmtime (three ISAs, three libcs) — the demo itself, not only the lock probe, runs on each. A plain
x87 i686 build is refused at compile time. The gate also has teeth: `-ffp-contract=fast` or `-ffast-math`
changes the lock hash and fails it, and a planted `std::sin` in `heat.hpp` is caught by its grep.
Not yet executed: an AArch64 or MSVC binary (both compile; neither can run in this sandbox).

### 4.2 Endianness
`core::Hasher` is byte-wise FNV-1a over raw object bytes → little-endian assumed. On s390x the same
state hashes differently. Cheap fix if a BE target ever ships: hash through an explicit
`store_le<T>()`. Not done, because it would move the golden hash of every platform to fix a platform
nobody is shipping.

### 4.3 `long` is 32-bit on Windows (LLP64) — fixed in WS-1
`mission_runtime.hpp` sized the `.gmb` with `std::ftell` into a `long`, and the `--game` launcher did
the same for the packed page. Both now go through `src/core/file_io.hpp`: a chunked `fread` loop with
`std::size_t` accounting, an explicit byte cap and an `int64_t` size, with no `ftell` anywhere in
`src/`. `[io]` in `tests/test_core.cpp` covers the cap, the missing-file path and a multi-chunk read.
Rule kept: **use `int64_t`/`std::size_t` for sizes in anything that touches a file.**

### 4.3b Windows build break found by cross-compiling (fixed)
`main.cpp` called `ShellExecuteA` under `WIN32_LEAN_AND_MEAN`, which removes `shellapi.h` from
`windows.h` — so the Windows build could not compile at all. Found by building the runtime with
`zig c++ -target x86_64-windows-gnu`; fixed with an explicit `#include <shellapi.h>` and a
`#pragma comment(lib, "shell32.lib")` for `cl`. The WASI build also lacked `system()`; the launcher
now returns "not opened" there instead of failing to link.

### 4.4 Small fixes made for this pass
* `concept_brain.hpp` opened the weights with `"r"` (text mode) while every other loader uses `"rb"`;
  on Windows text mode silently rewrites CRLF. Now `"rb"` — byte-identical on Linux, correct on Windows.
* `main()` now calls `std::setlocale(LC_NUMERIC, "C")` before anything else. `config.hpp` and
  `concept_brain.hpp` parse floats with `strtod`/`sscanf`, which honour the process locale — on a
  comma-decimal machine (de_DE, fr_FR) `"1.5"` would have parsed as `1.0` and the whole tuning table
  would have been wrong. This is the single nastiest real bug found by this audit.
* *Considered and rejected:* adding `_M_IX86` to the SSE guard. It would give 32-bit MSVC the SSE
  path, but 32-bit Windows is a compatibility target, not a performance one, and scalar is correct.

### 4.5 Things that are already portable and should stay that way
No `virtual`, no RTTI, no exceptions, no threads, no `dlopen`, no locale-sensitive parsing
(`strtod` is used on config floats — it *is* locale-sensitive; set `LC_NUMERIC=C` at startup or the
parser changes meaning on a comma-decimal machine. **Open item.**), no `time()` in the simulation
(enforced by a CI grep gate), forward-slash relative paths (`content/...`) which Win32 accepts.

## 5. How to use it

```bash
python3 scripts/build_cross.py --list                  # what can this machine build?
python3 scripts/build_cross.py --explain wasi-wasm32    # exact argv + install steps
python3 scripts/build_cross.py --target linux-x86_64 --run-selftest
python3 scripts/build_cross.py --all                    # everything reachable, dist/manifest.json
```

```bat
build.bat                 :: Windows exe (MSVC/MinGW), unchanged
build.bat list            :: same matrix, from cmd.exe
build.bat cross --all     :: delegate the matrix to the driver
```

Toolchain acquisition, in the order that gets you the most targets for the least pain:
`zig` (Linux glibc/musl, Windows-GNU, macOS in one 50 MB download) → `emsdk` + `wasi-sdk` (wasm) →
Android NDK (4 ABIs) → Debian cross `g++` packages (riscv64/ppc64le/s390x/loongarch64, which zig
does not carry) → a Mac (macOS + iOS, no substitute).

## 6. Honest boundaries

1. **iOS cannot be produced from a `.bat`.** Not a missing feature: the SDK ships in Xcode, Xcode is
   macOS-only, the licence restricts it to Apple hardware, and App Store uploads since 2026-04-28
   must come from Xcode 26 / iOS 26 SDK. Cloud Macs are the standard workaround and they still don't
   put an Apple compiler on your Windows box.
2. **Android produces a runnable ELF, not an APK.** Packaging needs Gradle + a manifest + signing.
3. **`--all` builds what is installed and prints why the rest were skipped.** It never claims a
   target it did not link.
4. **The 45-case test suite runs on the host only.** Cross targets are verified by compiling and, for
   native targets, by `--selftest`; there is no emulator in the loop (`qemu-user` would be the next
   step for riscv64/s390x).
5. **Determinism across platforms is not claimed** (§4.1). Per-platform replay determinism is.
6. **The GPU matrix is documentation, not code.** The only GPU code in the repo is WebGL2, and its
   gate is a stubbed GL context (`tools/ci/check_studio.js`), not a screenshot.

## 7. Sources

[^llvmm]: llvm-mingw `20261020` with LLVM 23.1.4 — <https://github.com/mstorsjo/llvm-mingw/releases>
[^ndk]: Android NDK revision history — r29 (Oct 2025) stable, r30 planned as LTS — <https://developer.android.com/ndk/downloads/revision_history>
[^abis]: Android ABIs (arm64-v8a, armeabi-v7a, x86, x86_64; riscv64 unsupported) — <https://developer.android.com/ndk/guides/abis>
[^emcc]: Emscripten 6.0.13 (Oct 2026) — <https://github.com/emscripten-core/emscripten/releases>
[^wasi]: wasi-sdk releases (wasm32-wasip1 default target, LLVM 23 era) — <https://github.com/WebAssembly/wasi-sdk/releases>
[^appstore]: App Store Connect requires Xcode 26 / iOS 26 SDK for uploads from 2026-04-28 — <https://developer.apple.com/news/>
[^xcode26]: Xcode 26.0 requires macOS 15.6+; 26.4+ requires macOS 26.2+ — <https://developer.apple.com/xcode/>
[^eula]: Xcode and Apple SDK licence: Apple-branded hardware only — <https://www.apple.com/legal/sla/docs/xcode.pdf>
[^moltenvk]: MoltenVK 1.4.2 — Vulkan 1.4 functionality on Metal; floor macOS 12 / iOS 15 — <https://github.com/KhronosGroup/MoltenVK>
[^lunarg]: “The State of Vulkan on Apple” (LunarG, Oct 2026): KosmicKrisp vs MoltenVK, iOS status — <https://www.lunarg.com/the-state-of-vulkan-on-apple-oct-2026/>
