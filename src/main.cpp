// ===========================================================================
//  src/main.cpp - GRIDFALL / Scorpion Venom Engine M0+M1 runtime
//
//  Modes:
//    --selftest            boot assertions (the dossier's §8.2 checks)
//    --demo                runs the scripted Rainline vertical-slice scenario,
//                          writes build/trace_rainline.json + build/demo.cmdlog
//    --replay <log>        re-simulates a command log at 20/60/144 render FPS and
//                          verifies the state hash matches the recorded one
//    --inspect             dumps ECS / navmesh / AI / mission state
//    --bench [ticks]       measures simulation throughput
//
//  There is no renderer in M1. The trace JSON feeds viewer/index.html, a replay
//  debugger, which is how this session's simulation is inspected visually.
// ===========================================================================
#include <clocale>
#include <cstdio>
#include <algorithm>
#include <cstdarg>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <ctime>
#include <chrono>
#include <limits>
#include <memory>
#include <vector>
#include <string>

// Launch-layer platform calls (working directory, tty detection, mkdir). These
// are not simulation code: nothing below them affects state_hash, and the
// wall-clock gate only forbids clocks inside the simulation headers.
#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <shellapi.h>          // ShellExecuteA: WIN32_LEAN_AND_MEAN drops it from windows.h
#  include <direct.h>
#  include <io.h>
#  if defined(_MSC_VER)
#    pragma comment(lib, "shell32.lib")   // cl does not link it by default (MinGW does)
#  endif
#else
#  include <unistd.h>
#  include <sys/stat.h>
#  include <sys/types.h>
#endif

#include "core/config.hpp"
#include "core/file_io.hpp"
#include "input/input_router.hpp"
#include "input/transport.hpp"
#include "input/transport_linux.hpp"
#include "input/transport_win32.hpp"
#include "core/time_groups.hpp"
#include "sim/simulation.hpp"
#include "sim/save_state.hpp"

using namespace gridfall;
using gridfall::math::Vec3;

#if defined(__APPLE__)
extern "C" int _NSGetExecutablePath(char*, uint32_t*);
#endif
namespace {

constexpr const char* kCfgPath     = "content/data/gameplay.cfg";
constexpr const char* kMissionPath = "content/missions/bin/m1_rainline_infiltration.gmb";
constexpr const char* kProfilePath = "content/data/input_profiles.cfg";

// ---------------------------------------------------------------------------
//  Launch environment
//
//  Everything in content/ is opened with a forward-slash path relative to the
//  working directory, which is what keeps the build portable. The cost is that
//  a double-clicked exe inherits whatever directory Explorer gives it - often
//  neither the repo root nor build/ - and then dies on the first missing file,
//  which reads to a player as "the window flashed and vanished".
//
//  So: find the content root once, at startup, from the working directory or by
//  walking up from the executable's own path, and cd there. Every existing
//  relative path in every module then works no matter where the process started.
// ---------------------------------------------------------------------------

bool path_exists(const std::string& p) {
    std::FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

std::string dir_of(const char* path) {
    const std::string s = path ? path : "";
    const size_t pos = s.find_last_of("/\\");
    return pos == std::string::npos ? std::string() : s.substr(0, pos + 1);
}

std::string current_dir() {
    char buf[4096];
#if defined(_WIN32)
    if (_getcwd(buf, sizeof buf)) return std::string(buf) + "\\";
#else
    if (getcwd(buf, sizeof buf)) return std::string(buf) + "/";
#endif
    return std::string();
}

// Absolute directory of the running executable, with trailing separator.
//
// argv[0] is not reliable for this: Explorer may pass a bare name, a shortcut
// may pass a relative path, and PATH lookup strips the directory entirely. The
// OS knows the real answer, so ask it.
std::string exe_dir(const char* argv0) {
    char buf[4096] = {};
#if defined(_WIN32)
    const DWORD n = GetModuleFileNameA(nullptr, buf, static_cast<DWORD>(sizeof buf));
    if (n > 0 && n < sizeof buf) return dir_of(buf);
#elif defined(__linux__)
    const ssize_t n = readlink("/proc/self/exe", buf, sizeof buf - 1);
    if (n > 0) { buf[n] = 0; return dir_of(buf); }
#elif defined(__APPLE__)
    uint32_t sz = static_cast<uint32_t>(sizeof buf);
    if (_NSGetExecutablePath(buf, &sz) == 0) return dir_of(buf);
#else
    (void)buf;                     // WASI / other: no OS query, argv[0] only
#endif
    // fall back to argv[0], resolved against the working directory
    std::string d = dir_of(argv0);
    if (d.empty()) return std::string();
    if (d[0] == '/' || (d.size() > 1 && d[1] == ':')) return d;
    return current_dir() + d;
}

bool is_dir(const std::string& d) {
#if defined(_WIN32)
    const DWORD a = GetFileAttributesA(d.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st{};
    return stat(d.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

void set_cwd(const std::string& d) {
    if (d.empty()) return;
#if defined(_WIN32)
    _chdir(d.c_str());
#else
    if (chdir(d.c_str()) != 0) { /* best effort: callers verify by probing */ }
#endif
}

bool stdin_is_interactive() {
#if defined(_WIN32)
    return _isatty(_fileno(stdin)) != 0;
#else
    return isatty(fileno(stdin)) != 0;
#endif
}

void wait_for_enter(const char* prompt) {
    std::printf("%s", prompt);
    std::fflush(stdout);
    int c;
    while ((c = std::fgetc(stdin)) != EOF && c != '\n') {}
}

// Create the parent directory of a file we are about to write, so `--demo` on a
// clean checkout (or from dist/, where build/ does not exist yet) still writes.
void ensure_parent_dir(const char* path) {
    const std::string p = path ? path : "";
    const size_t pos = p.find_last_of("/\\");
    if (pos == std::string::npos || pos == 0) return;
    const std::string dir = p.substr(0, pos);
    if (dir.empty() || is_dir(dir)) return;
#if defined(_WIN32)
    _mkdir(dir.c_str());
#else
    if (mkdir(dir.c_str(), 0775) != 0) { /* exists or cannot be created */ }
#endif
}

// Returns the content root with a trailing separator, or "" when the working
// directory is already correct (or when nothing was found).
std::string find_content_root(const char* argv0, const std::string& override_dir) {
    if (!override_dir.empty()) {
        std::string d = override_dir;
        if (d.back() != '/' && d.back() != '\\') d += '/';
        if (path_exists(d + kCfgPath)) return d;
        std::fprintf(stderr, "[launch] --root %s does not contain %s\n", override_dir.c_str(), kCfgPath);
        return std::string();
    }
    if (path_exists(kCfgPath)) return std::string();          // cwd is right

    std::string dir = exe_dir(argv0);
    if (dir.empty()) return std::string();
    for (int up = 0; up < 8; ++up) {
        if (path_exists(dir + kCfgPath)) return dir;
        std::string trimmed = dir;
        while (!trimmed.empty() && (trimmed.back() == '/' || trimmed.back() == '\\')) trimmed.pop_back();
        const size_t pos = trimmed.find_last_of("/\\");
        if (pos == std::string::npos || (pos == 2 && trimmed.size() >= 2 && trimmed[1] == ':')) break;
        dir = trimmed.substr(0, pos + 1);
    }
    return std::string();
}

// One line per launch, next to the exe: after a window that "flashed", this is
// the only artifact that survives to say what was actually attempted.
std::FILE* g_launch_log = nullptr;

// How the content root was resolved this run ("working directory", "walked up
// from the executable to <dir>", "NOT FOUND", "--root <dir>"). main() fills it
// before anything can chdir, so --diag can still explain the original launch.
std::string g_root_note = "NOT FOUND";

void launch_log_open(const char* argv0) {
    std::string path = exe_dir(argv0);
    path += "gridfall_launch.log";
    g_launch_log = std::fopen(path.c_str(), "ab");
    if (!g_launch_log) g_launch_log = std::fopen("gridfall_launch.log", "ab");
}

void launch_log(const char* fmt, ...) {
    if (!g_launch_log) return;
    std::time_t now = std::time(nullptr);
    char stamp[32] = "?";
    const std::tm* tm_ = std::localtime(&now);
    if (tm_ && std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", tm_)) {}
    std::fprintf(g_launch_log, "%s ", stamp);
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(g_launch_log, fmt, ap);
    va_end(ap);
    std::fputc('\n', g_launch_log);
    std::fflush(g_launch_log);
}

// ---------------------------------------------------------------------------
//  Launching the 3D game
//
//  The console runtime and the WebGL2 game are two front ends of the same data:
//  the runtime owns determinism and the tests, the browser page owns the frame.
//  Option 8 / --game hands the player from one to the other.
//
//  Never shell a user-supplied path: the path is generated here, only ever
//  "viewer/grided_studio.html" or "viewer/studio/index.html" resolved against
//  the content root, so quotes and metacharacters cannot leak into the command.
// ---------------------------------------------------------------------------
inline constexpr const char* kGamePacked = "viewer/grided_studio.html";
inline constexpr const char* kGameSource = "viewer/studio/index.html";
// --game --trailer: the boot card holds ~3 s, then hard-cuts into play on the
// drill bus with the HUD hidden and a letterbox. File associations drop URL
// fragments, so a static forwarder carries the #trailer flag.
inline constexpr const char* kGameTrailer = "viewer/trailer.html";

struct GameCheck {
    const char* path = nullptr;
    int64_t     bytes = 0;         // LLP64-safe (never a `long` from ftell)
    bool        packed = false;      // has the trace + brain embedded
};

GameCheck find_game() {
    GameCheck out{};
    // packed file first (self-contained: no network, trace + brain inline)
    const int64_t packed = core::file_size_bytes(kGamePacked);
    if (packed >= 0) {
        out.bytes = packed;
        // a packed file is >100 KiB; the small one is the un-packed source
        out.packed = out.bytes > 100 * 1024;
        out.path = kGamePacked;
    }
    if (!out.path) {
        const int64_t source = core::file_size_bytes(kGameSource);
        if (source >= 0) {
            out.bytes = source;
            out.path = kGameSource;
        }
    }
    return out;
}

// Opens a path with the platform's default handler. Returns true when a launcher
// was invoked. GRIDFALL_NO_OPEN=1 or a non-tty stdout suppresses the launch, so
// CI and piped .bat use can exercise the path resolution without a browser.
bool open_with_default_app(const char* path) {
    const char* no_open = std::getenv("GRIDFALL_NO_OPEN");
    if (no_open && no_open[0] && no_open[0] != '0') return false;
    if (!stdin_is_interactive()) return false;
#if defined(_WIN32)
    // ShellExecuteA is in shell32; the .bat links it explicitly as well.
    const HINSTANCE r = ShellExecuteA(nullptr, "open", path, nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) > 32) return true;
    // fall back to the shell's own association handler
    std::string cmd = "start \"\" \"";
    cmd += path;
    cmd += "\"";
    return std::system(cmd.c_str()) == 0;
#elif defined(__APPLE__)
    std::string cmd = "open \"";
    cmd += path;
    cmd += "\"";
    return std::system(cmd.c_str()) == 0;
#elif defined(__wasi__) || defined(__EMSCRIPTEN__)
    (void)path;                     // no process spawning in a WASI/Emscripten sandbox
    return false;
#else
    const char* launchers[] = {"xdg-open", "gio open", "sensible-browser", "firefox", "chromium"};
    for (const char* l : launchers) {
        std::string cmd = l;
        cmd += " \"";
        cmd += path;
        cmd += "\" >/dev/null 2>&1";
        if (std::system(cmd.c_str()) == 0) return true;
    }
    return false;
#endif
}

// --game [--trailer] / menu option 8
int launch_game(bool force_open, bool trailer = false) {
    const GameCheck g = find_game();
    if (!g.path) {
        std::fprintf(stderr,
            "[game] %s is not in this tree. Build it first:\n"
            "         python3 scripts/pack_viewer.py --template viewer/studio/index.html \\\n"
            "             --brain content/data/ai_concepts.weights --out viewer/grided_studio.html\n"
            "       (the page is generated from viewer/studio/index.html plus the run's trace)\n",
            kGamePacked);
        return 3;
    }
    const std::string abs = current_dir() + g.path;
    std::printf("[game] %s (%lld KiB, %s)\n", g.path, static_cast<long long>(g.bytes / 1024),
                g.packed ? "self-contained: trace + brain embedded" : "UNPACKED source - no trace data");
    std::printf("[game] %s\n", abs.c_str());
    if (!g.packed) {
        std::printf("[game] this is the un-packed source; pack it for a playable build:\n"
                    "         python3 scripts/pack_viewer.py --template viewer/studio/index.html \\\n"
                    "             --brain content/data/ai_concepts.weights --out viewer/grided_studio.html\n");
    }
    std::string target = abs;
    if (trailer) {
        if (!g.packed || core::file_size_bytes(kGameTrailer) < 0) {
            std::fprintf(stderr, "[game] --trailer needs the packed game and %s\n", kGameTrailer);
            return 3;
        }
        target = current_dir() + kGameTrailer;
        std::printf("[game] trailer mode: %s -> %s#trailer\n", kGameTrailer, g.path);
        std::printf("[game] %s\n", target.c_str());
        std::printf("[game] the RATED M card holds 3.2 s, then cuts into play on the drill 808 bus\n");
    }
    const bool opened = (force_open || true) ? open_with_default_app(target.c_str()) : false;
    if (opened) std::printf("[game] opened in the default browser - play with WASD, LMB/RMB, V, E\n");
    else std::printf("[game] not opened (batch mode, GRIDFALL_NO_OPEN=1, or no launcher found).\n"
                     "[game] open the path above in a browser to play.\n");
    return 0;
}

const char* platform_name() {
#if defined(_WIN32)
    return "Windows";
#elif defined(__APPLE__)
    return "macOS / iOS";
#elif defined(__ANDROID__)
    return "Android";
#elif defined(__linux__)
    return "Linux";
#else
    return "unknown";
#endif
}

const char* compiler_name() {
#if defined(_MSC_VER)
    return "MSVC";
#elif defined(__clang__)
    return "clang";
#elif defined(__GNUC__)
    return "gcc";
#else
    return "unknown compiler";
#endif
}

// ---------------------------------------------------------------------------
//  command log: the replay artifact (input + hash, never wall-clock)
// ---------------------------------------------------------------------------
struct ConsoleRecord {
    uint64_t tick = 0;       // applied before this tick's frame
    std::string line;
};
struct CommandLog {
    std::vector<sim::CommandFrame> frames;
    std::vector<ConsoleRecord> console;    // v3: dev console lines, in order
    uint64_t final_hash = 0;
    uint32_t seed = 0;
};

// Applies every console line recorded for the tick the sim is about to run.
void apply_console_records(sim::Simulation& sim, const CommandLog& log, size_t& cursor) {
    while (cursor < log.console.size() && log.console[cursor].tick == sim.tick_count()) {
        sim.console_line(log.console[cursor].line.c_str());
        ++cursor;
    }
}

bool write_cmdlog(const char* path, const CommandLog& log) {
    ensure_parent_dir(path);
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    std::fwrite("GCL1", 1, 4, f);
    const uint32_t version = 3;   // v2 adds the left hand / swap / mount bits, v3 console lines
    std::fwrite(&version, 4, 1, f);
    const uint32_t count = static_cast<uint32_t>(log.frames.size());
    std::fwrite(&count, 4, 1, f);
    std::fwrite(&log.seed, 4, 1, f);
    std::fwrite(&log.final_hash, 8, 1, f);
    for (const auto& fr : log.frames) {
        const float values[6] = {fr.move_x, fr.move_z, fr.aim_yaw, fr.aim_pitch,
                                 static_cast<float>(fr.sprint), static_cast<float>(fr.crouch)};
        std::fwrite(values, sizeof(float), 6, f);
        const uint8_t bits = static_cast<uint8_t>(fr.venom | (fr.fire << 1) | (fr.interact << 2));
        std::fwrite(&bits, 1, 1, f);
        const uint8_t bits2 = static_cast<uint8_t>(fr.fire_left | (fr.swap << 1) | (fr.mount << 2));
        std::fwrite(&bits2, 1, 1, f);
    }
    const uint32_t lines = static_cast<uint32_t>(log.console.size());
    std::fwrite(&lines, 4, 1, f);
    for (const ConsoleRecord& r : log.console) {
        const uint16_t len = static_cast<uint16_t>(std::min<size_t>(r.line.size(), 1024));
        std::fwrite(&r.tick, 8, 1, f);
        std::fwrite(&len, 2, 1, f);
        std::fwrite(r.line.data(), 1, len, f);
    }
    std::fclose(f);
    return true;
}

bool read_cmdlog(const char* path, CommandLog& out) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    char magic[4];
    if (std::fread(magic, 1, 4, f) != 4 || std::memcmp(magic, "GCL1", 4) != 0) { std::fclose(f); return false; }
    uint32_t version = 0, count = 0;
    if (std::fread(&version, 4, 1, f) != 1 || version < 1 || version > 3) { std::fclose(f); return false; }
    if (std::fread(&count, 4, 1, f) != 1) { std::fclose(f); return false; }
    if (std::fread(&out.seed, 4, 1, f) != 1) { std::fclose(f); return false; }
    if (std::fread(&out.final_hash, 8, 1, f) != 1) { std::fclose(f); return false; }
    out.frames.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        float v[6];
        uint8_t bits = 0;
        if (std::fread(v, sizeof(float), 6, f) != 6) { std::fclose(f); return false; }
        if (std::fread(&bits, 1, 1, f) != 1) { std::fclose(f); return false; }
        sim::CommandFrame fr{};
        fr.move_x = v[0]; fr.move_z = v[1]; fr.aim_yaw = v[2]; fr.aim_pitch = v[3];
        fr.sprint = static_cast<uint8_t>(v[4]); fr.crouch = static_cast<uint8_t>(v[5]);
        fr.venom  = bits & 1u;
        fr.fire   = (bits >> 1) & 1u;
        fr.interact = (bits >> 2) & 1u;
        if (version >= 2) {
            uint8_t bits2 = 0;
            if (std::fread(&bits2, 1, 1, f) != 1) { std::fclose(f); return false; }
            fr.fire_left = bits2 & 1u;
            fr.swap      = (bits2 >> 1) & 1u;
            fr.mount     = (bits2 >> 2) & 1u;
        }
        out.frames[i] = fr;
    }
    out.console.clear();
    if (version >= 3) {
        uint32_t lines = 0;
        if (std::fread(&lines, 4, 1, f) != 1 || lines > count + 1) { std::fclose(f); return false; }
        uint64_t prev = 0;
        for (uint32_t i = 0; i < lines; ++i) {
            ConsoleRecord r;
            uint16_t len = 0;
            if (std::fread(&r.tick, 8, 1, f) != 1 || std::fread(&len, 2, 1, f) != 1 || len > 1024 || r.tick < prev) {
                std::fclose(f);
                return false;
            }
            r.line.resize(len);
            if (len && std::fread(&r.line[0], 1, len, f) != len) { std::fclose(f); return false; }
            prev = r.tick;
            out.console.push_back(std::move(r));
        }
    }
    std::fclose(f);
    return true;
}

// ---------------------------------------------------------------------------
//  trace writer (feeds viewer/index.html)
// ---------------------------------------------------------------------------
// Story text (charge titles, offices) is authored data: escape it for JSON.
std::string json_safe(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (char ch : in) {
        if (ch == '"' || ch == '\\') { out.push_back('\\'); out.push_back(ch); }
        else if (static_cast<unsigned char>(ch) >= 0x20) out.push_back(ch);
    }
    return out;
}

bool write_trace(const char* path, const sim::Simulation& s, const core::Config& cfg) {
    ensure_parent_dir(path);
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    const auto& geo = s.geometry();

    std::fprintf(f, "{\n");
    std::fprintf(f, "  \"format\": \"gridfall-trace-2\",\n");
    std::fprintf(f, "  \"config_hash\": \"%016llx\",\n", static_cast<unsigned long long>(cfg.hash()));
    std::fprintf(f, "  \"seed\": 722984704,\n");
    std::fprintf(f, "  \"ticks\": %llu,\n", static_cast<unsigned long long>(s.tick_count()));
    std::fprintf(f, "  \"state_hash\": \"%016llx\",\n", static_cast<unsigned long long>(s.state_hash()));
    std::fprintf(f, "  \"mission\": {\"name\": \"%s\", \"done\": %u, \"total\": %u, \"completed\": %s},\n",
                 s.mission().str(0).c_str(), s.mission().done_count(),
                 static_cast<unsigned>(s.mission().objectives().size()),
                 s.mission().completed() ? "true" : "false");

    // static geometry
    std::fprintf(f, "  \"boxes\": [\n");
    for (uint32_t i = 0; i < geo.count(); ++i) {
        const auto mn = geo.box_min(i);
        const auto mx = geo.box_max(i);
        std::fprintf(f, "    {\"id\":%u,\"min\":[%.2f,%.2f,%.2f],\"max\":[%.2f,%.2f,%.2f],\"mat\":%u,\"flags\":%u%s}%s\n",
                     i, static_cast<double>(mn.x), static_cast<double>(mn.y), static_cast<double>(mn.z),
                     static_cast<double>(mx.x), static_cast<double>(mx.y), static_cast<double>(mx.z),
                     static_cast<unsigned>(geo.material(i)), static_cast<unsigned>(geo.box_flags(i)),
                     geo.active(i) ? "" : ",\"destroyed\":true",
                     (i + 1 < geo.count()) ? "," : "");
    }
    std::fprintf(f, "  ],\n");

    // structural members
    std::fprintf(f, "  \"members\": [\n");
    for (uint32_t i = 0; i < s.graph().count(); ++i) {
        const auto& m = s.graph().member(i);
        std::fprintf(f, "    {\"id\":%u,\"box\":%u,\"state\":%u,\"load\":%.2f,\"hp\":%.1f}%s\n",
                     i, m.box, static_cast<unsigned>(m.state), static_cast<double>(m.load),
                     static_cast<double>(m.hp), (i + 1 < s.graph().count()) ? "," : "");
    }
    std::fprintf(f, "  ],\n");

    // mission volumes (authored in YAML, compiled into the .gmb) + cutscene beats
    std::fprintf(f, "  \"volumes\": [\n");
    const auto& vols = s.mission().volumes();
    for (size_t i = 0; i < vols.size(); ++i) {
        std::fprintf(f, "    {\"id\":\"%s\",\"c\":[%.2f,%.2f,%.2f],\"r\":%.2f,\"y\":[%.2f,%.2f]}%s\n",
                     vols[i].id.c_str(), static_cast<double>(vols[i].cx), static_cast<double>(vols[i].cy),
                     static_cast<double>(vols[i].cz), static_cast<double>(vols[i].radius_m),
                     static_cast<double>(vols[i].min_y), static_cast<double>(vols[i].max_y),
                     (i + 1 < vols.size()) ? "," : "");
    }
    std::fprintf(f, "  ],\n");
    std::fprintf(f, "  \"beats\": [\n");
    const auto& beats = s.mission().beats();
    for (size_t i = 0; i < beats.size(); ++i) {
        std::fprintf(f, "    {\"pct\":%u,\"label\":\"%s\"}%s\n",
                     static_cast<unsigned>(beats[i].pct), beats[i].label.c_str(),
                     (i + 1 < beats.size()) ? "," : "");
    }
    std::fprintf(f, "  ],\n");

    // objectives + branches
    std::fprintf(f, "  \"objectives\": [\n");
    const auto& objs = s.mission().objectives();
    for (size_t i = 0; i < objs.size(); ++i) {
        std::fprintf(f, "    {\"name\":\"%s\",\"state\":%u}%s\n", objs[i].name.c_str(),
                     static_cast<unsigned>(objs[i].state), (i + 1 < objs.size()) ? "," : "");
    }
    std::fprintf(f, "  ],\n");

    // EXTRADITED / CUSTODY LOCK: the last arrest report (charge sheet) if any
    const auto& ar = s.last_arrest();
    if (ar.tick != 0 || ar.charge_count != 0) {
        std::fprintf(f, "  \"arrest\": {\"tick\":%llu,\"cause\":%u,\"tier\":%u,\"peak\":%u,\"kills\":%u,"
                        "\"grid_units\":%u,\"structures\":%u,\"counts\":%u,\"prosecutor\":\"%s\",\"office\":\"%s\",\"charges\":[",
                     static_cast<unsigned long long>(ar.tick), static_cast<unsigned>(ar.cause), ar.heat_tier,
                     ar.peak_tier, ar.kills, ar.grid_units_killed, ar.structures, ar.total_counts,
                     json_safe(s.charge_sheet().prosecutor).c_str(), json_safe(s.charge_sheet().office).c_str());
        for (uint32_t k = 0; k < ar.charge_count; ++k) {
            std::fprintf(f, "{\"counts\":%u,\"title\":\"%s\"}%s", static_cast<unsigned>(ar.charges[k].counts),
                         json_safe(s.charge_sheet().rules[ar.charges[k].rule].title).c_str(),
                         (k + 1 < ar.charge_count) ? "," : "");
        }
        std::fprintf(f, "]},\n");
    }

    // events
    std::fprintf(f, "  \"events\": [\n");
    const auto& evs = s.trace_events();
    for (size_t i = 0; i < evs.size(); ++i) {
        std::fprintf(f, "    {\"tick\":%llu,\"kind\":\"%s\",\"text\":\"%s\"}%s\n",
                     static_cast<unsigned long long>(evs[i].tick), evs[i].kind, evs[i].text,
                     (i + 1 < evs.size()) ? "," : "");
    }
    std::fprintf(f, "  ],\n");

    // samples (gridfall-trace-2: M2 adds hp/weapons/heat evidence/vehicles/
    // shells/beats and, on every Nth sample, the concept-brain logits)
    std::fprintf(f, "  \"samples\": [\n");
    const auto& samples = s.trace();
    for (size_t i = 0; i < samples.size(); ++i) {
        const auto& sm = samples[i];
        std::fprintf(f,
            "    {\"t\":%llu,\"p\":[%.3f,%.3f,%.3f],\"light\":%.3f,\"venom\":%.3f,\"debt\":%.3f,"
            "\"heat\":%u,\"hs\":%.2f,\"alarm\":%s,\"radio\":%u,\"destroyed\":%u,\"od\":%u,\"ot\":%u,"
            "\"hp\":%.1f,\"oc\":%.1f,\"lw\":%u,\"rw\":%u,\"mnt\":%d,\"atu\":%u,\"beat\":%d,\"ev\":[",
            static_cast<unsigned long long>(sm.tick),
            static_cast<double>(sm.player.x), static_cast<double>(sm.player.y), static_cast<double>(sm.player.z),
            static_cast<double>(sm.player_light), static_cast<double>(sm.venom_meter),
            static_cast<double>(sm.neural_debt), sm.heat_tier, static_cast<double>(sm.heat_score),
            sm.alarm ? "true" : "false", sm.radio_active, sm.destroyed_members,
            sm.objectives_done, sm.objectives_total,
            static_cast<double>(sm.hp), static_cast<double>(sm.overcharge),
            static_cast<unsigned>(sm.left_weapon), static_cast<unsigned>(sm.right_weapon),
            static_cast<int>(sm.mounted), sm.atu_count,
            sm.active_beat == 0xFFFFFFFFu ? -1 : static_cast<int>(sm.active_beat));
        for (uint32_t k = 0; k < 7; ++k) {
            std::fprintf(f, "%.2f%s", static_cast<double>(sm.evidence[k]), (k < 6) ? "," : "");
        }
        std::fprintf(f, "],\"x\":[");
        for (uint32_t k = 0; k < sm.destroyed_box_count; ++k) {
            std::fprintf(f, "%u%s", sm.destroyed_boxes[k], (k + 1 < sm.destroyed_box_count) ? "," : "");
        }
        std::fprintf(f, "],\"a\":[");
        for (uint32_t a = 0; a < sm.agent_count; ++a) {
            const auto& ag = sm.agents[a];
            // 0-2 pos, 3 state, 4 concept, 5 suspicion, 6 hp, 7 role, 8 atu, 9 counter-Venom,
            // 10 wave, 11 facing, 12 corpse cause, 13 lowered, 14 grappled,
            // 15 team, 16 boss kind, 17 camo, 18 plates (WS-5)
            std::fprintf(f, "[%.2f,%.2f,%.2f,%u,%u,%.2f,%.1f,%u,%u,%u,%u,%.3f,%u,%u,%u,%u,%u,%u,%u]%s",
                         static_cast<double>(ag.x), static_cast<double>(ag.y), static_cast<double>(ag.z),
                         static_cast<unsigned>(ag.state), ag.concept_id, static_cast<double>(ag.suspicion),
                         static_cast<double>(ag.hp), static_cast<unsigned>(ag.role),
                         static_cast<unsigned>(ag.is_atu), static_cast<unsigned>(ag.counter_venom),
                         static_cast<unsigned>(ag.wave), static_cast<double>(ag.facing),
                         static_cast<unsigned>(ag.cause), static_cast<unsigned>(ag.lowered),
                         static_cast<unsigned>(ag.grappled), static_cast<unsigned>(ag.team),
                         static_cast<unsigned>(ag.boss), static_cast<unsigned>(ag.camo),
                         static_cast<unsigned>(ag.plates),
                         (a + 1 < sm.agent_count) ? "," : "");
        }
        std::fprintf(f, "],\"v\":[");
        for (uint32_t v = 0; v < sm.vehicle_count; ++v) {
            const auto& vh = sm.vehicles[v];
            std::fprintf(f, "[%u,%.2f,%.2f,%.2f,%.3f,%.0f,%u,%u,%.2f,%.2f,%u]%s", static_cast<unsigned>(vh.type),
                         static_cast<double>(vh.x), static_cast<double>(vh.y), static_cast<double>(vh.z),
                         static_cast<double>(vh.yaw), static_cast<double>(vh.health),
                         static_cast<unsigned>(vh.occupied), static_cast<unsigned>(vh.role),
                         static_cast<double>(vh.spot_x), static_cast<double>(vh.spot_z),
                         static_cast<unsigned>(vh.lit), (v + 1 < sm.vehicle_count) ? "," : "");
        }
        std::fprintf(f, "],\"sh\":[");
        for (uint32_t k = 0; k < sm.shell_count; ++k) {
            const auto& sh = sm.shells[k];
            std::fprintf(f, "[%.2f,%.2f,%.2f,%u,%u]%s", static_cast<double>(sh.x), static_cast<double>(sh.y),
                         static_cast<double>(sh.z), static_cast<unsigned>(sh.weapon),
                         static_cast<unsigned>(sh.faction), (k + 1 < sm.shell_count) ? "," : "");
        }
        // WS-3: sector phase + timers, Kira's flash blindness, custody countdown,
        // deployed wave mask, live throwables / smoke clouds / bombardment marks
        std::fprintf(f, "],\"ph\":%u,\"at\":%.1f,\"et\":%.1f,\"fl\":%.2f,\"cu\":%d,\"wm\":%u,\"th\":[",
                     static_cast<unsigned>(sm.phase), static_cast<double>(sm.alert_timer),
                     static_cast<double>(sm.evasion_timer), static_cast<double>(sm.flash),
                     static_cast<int>(sm.custody_ticks), sm.wave_mask);
        for (uint32_t k = 0; k < sm.throw_count; ++k) {
            std::fprintf(f, "[%.2f,%.2f,%.2f,%u]%s", static_cast<double>(sm.throws[k][0]),
                         static_cast<double>(sm.throws[k][1]), static_cast<double>(sm.throws[k][2]),
                         static_cast<unsigned>(sm.throws[k][3]), (k + 1 < sm.throw_count) ? "," : "");
        }
        std::fprintf(f, "],\"sm\":[");
        for (uint32_t k = 0; k < sm.smoke_count; ++k) {
            std::fprintf(f, "[%.2f,%.2f,%.2f]%s", static_cast<double>(sm.smokes[k][0]),
                         static_cast<double>(sm.smokes[k][1]), static_cast<double>(sm.smokes[k][2]),
                         (k + 1 < sm.smoke_count) ? "," : "");
        }
        std::fprintf(f, "],\"st\":[");
        for (uint32_t k = 0; k < sm.strike_count; ++k) {
            std::fprintf(f, "[%.2f,%.2f,%.2f,%d]%s", static_cast<double>(sm.strikes[k][0]),
                         static_cast<double>(sm.strikes[k][1]), static_cast<double>(sm.strikes[k][2]),
                         static_cast<int>(sm.strikes[k][3]), (k + 1 < sm.strike_count) ? "," : "");
        }
        // WS-4: recoil springs (pitch rad, yaw rad, FOV punch deg, kickback m),
        // CQC grapple (mode, hazard, ticks left), Venom surge HP cap, regen lock
        std::fprintf(f, "],\"rc\":[%.4f,%.4f,%.3f,%.4f],\"gr\":[%u,%u,%d],\"hm\":%.0f,\"rl\":%d",
                     static_cast<double>(sm.recoil_pitch), static_cast<double>(sm.recoil_yaw),
                     static_cast<double>(sm.recoil_fov), static_cast<double>(sm.recoil_kick),
                     static_cast<unsigned>(sm.grapple_mode), static_cast<unsigned>(sm.grapple_hazard),
                     static_cast<int>(sm.grapple_ticks), static_cast<double>(sm.hp_max),
                     static_cast<int>(sm.regen_lock));
        // WS-5: Winters Files bitmask + the files still lying in the level
        std::fprintf(f, ",\"wf\":%u,\"in\":[", static_cast<unsigned>(sm.winters_mask));
        for (uint32_t k = 0; k < sm.intel_count; ++k) {
            std::fprintf(f, "[%.2f,%.2f,%.2f,%d]%s", static_cast<double>(sm.intel[k][0]),
                         static_cast<double>(sm.intel[k][1]), static_cast<double>(sm.intel[k][2]),
                         static_cast<int>(sm.intel[k][3]), (k + 1 < sm.intel_count) ? "," : "");
        }
        std::fprintf(f, "]");
        // WS-6: sound cues since the previous sample, evaluated at Kira's ears:
        // [tick, kind, x, y, z, gain, lowpass Hz, RT60 s, LFE gain, LFE Hz,
        //  delay ms, path], plus the hitstop duck on the ambient/music buses
        std::fprintf(f, ",\"dk\":%.4f,\"au\":[", static_cast<double>(sm.duck_gain));
        for (uint32_t k = 0; k < sm.cue_count; ++k) {
            const float* c = sm.cues[k];
            std::fprintf(f, "[%d,%d,%.2f,%.2f,%.2f,%.5f,%.0f,%.3f,%.5f,%.0f,%.1f,%d]%s", static_cast<int>(c[0]),
                         static_cast<int>(c[1]), static_cast<double>(c[2]), static_cast<double>(c[3]),
                         static_cast<double>(c[4]), static_cast<double>(c[5]), static_cast<double>(c[6]),
                         static_cast<double>(c[7]), static_cast<double>(c[8]), static_cast<double>(c[9]),
                         static_cast<double>(c[10]), static_cast<int>(c[11]), (k + 1 < sm.cue_count) ? "," : "");
        }
        std::fprintf(f, "]");
        // Grid belief map: [revisions, suspect cells, locked cells, Kira's cell
        // log-odds, [[x, z, log-odds] strongest leads first]]
        std::fprintf(f, ",\"bl\":[%u,%u,%u,%.3f,[", sm.belief_updates, sm.belief_suspect, sm.belief_locked,
                     static_cast<double>(sm.belief_kira));
        for (uint32_t k = 0; k < sm.belief_top_count; ++k) {
            std::fprintf(f, "[%.1f,%.1f,%.3f]%s", static_cast<double>(sm.belief_top[k][0]),
                         static_cast<double>(sm.belief_top[k][1]), static_cast<double>(sm.belief_top[k][2]),
                         (k + 1 < sm.belief_top_count) ? "," : "");
        }
        std::fprintf(f, "]]");
        if (sm.logits_valid) {
            std::fprintf(f, ",\"lg\":[");
            for (uint32_t a = 0; a < sm.agent_count; ++a) {
                std::fprintf(f, "[");
                for (uint32_t c = 0; c < ai::kConceptCount; ++c) {
                    std::fprintf(f, "%.2f%s", static_cast<double>(sm.agents[a].logits[c]),
                                 (c + 1 < ai::kConceptCount) ? "," : "");
                }
                std::fprintf(f, "]%s", (a + 1 < sm.agent_count) ? "," : "");
            }
            std::fprintf(f, "]");
        }
        std::fprintf(f, "}%s\n", (i + 1 < samples.size()) ? "," : "");
    }
    std::fprintf(f, "  ]\n}\n");
    std::fclose(f);
    return true;
}

// ---------------------------------------------------------------------------
//  scripted scenario: the Rainline infiltration, used for the demo + replay
// ---------------------------------------------------------------------------
// The M2 vertical slice, played by a deterministic bot. It exercises the whole
// milestone in one run: crouched stealth approach -> 12 ga wall breach ->
// weak-point scan -> structural collapse -> radio interruption (kill the caller
// inside the 1.5 s window) -> stairwell sprint to the transit volume. Damage is
// resolved through the real projectile/trauma pipeline, so the run is only
// reproducible because every system below is deterministic.
sim::CommandFrame scripted_frame(const sim::Simulation& s, uint64_t t) {
    sim::CommandFrame c{};
    const Vec3 p = s.player_pos();
    auto face = [&](float tx, float tz) { c.aim_yaw = detmath::atan2(tx - p.x, tz - p.z); };
    auto pitch_to = [&](float tx, float ty, float tz) {
        const float flat = std::sqrt((tx - p.x) * (tx - p.x) + (tz - p.z) * (tz - p.z));
        c.aim_pitch = detmath::atan2(ty - (p.y + 1.55f), flat);
    };

    // --- objective state machine -------------------------------------------
    const uint32_t done      = s.mission().done_count();
    const uint32_t destroyed = s.graph().destroyed_count();
    const uint32_t scanned   = s.scanned_count();

    if (done < 1) {                                   // approach checkpoint 04
        c.move_x = 1.0f;
        c.crouch = 1;
        face(-6.0f, 0.0f);
    } else if (destroyed < 1) {                       // breach the perimeter with 12 ga
        face(-6.0f, p.z);
        c.move_x = (p.x > -8.6f) ? -1.0f : ((p.x < -10.0f) ? 1.0f : 0.0f);
        c.fire = (t % 8 == 0) ? 1 : 0;
    } else if (scanned < 4) {                         // scan the arcade weak points
        c.move_x = (p.x < 4.1f) ? 1.0f : ((p.x > 4.4f) ? -1.0f : 0.0f);
        c.sprint = (p.x < 3.0f) ? 1 : 0;
        c.interact = 1;
        face(2.0f, 0.0f);
    } else if (destroyed < 3) {                       // bring the arcade down
        const bool flip = ((t / 30) % 2) == 0;
        face(flip ? 2.0f : 6.0f, flip ? -3.0f : 3.0f);
        c.aim_pitch = 0.12f;
        c.fire = (t % 6 == 0) ? 1 : 0;
    } else {                                          // stairwell sprint to transit
        c.sprint = 1;
        // run the stairwell, then steer onto the north_transit volume centre
        // (15.9, 4.2, 0): where she came out of the arcade decides her lane
        c.move_x = (p.x < 16.2f) ? 1.0f : 0.0f;
        if (p.x > 13.0f) {
            const float dx = 15.9f - p.x, dz = 0.0f - p.z;
            const float d = std::sqrt(dx * dx + dz * dz);
            c.move_x = d > 0.3f ? dx / d : 0.0f;
            c.move_z = d > 0.3f ? dz / d : 0.0f;
        }
        if (p.x > 11.0f && s.venom_meter() > 0.3f) c.venom = 1;
        face(18.0f, 0.0f);
    }

    // --- priority 1: a hostile is mid-radio-call -> cut the broadcast ------
    Vec3 radio{};
    if (s.active_radio_call(radio)) {
        const Vec3 eye{p.x, p.y + 1.55f, p.z, 0.0f};
        const Vec3 chest{radio.x, radio.y + 1.15f, radio.z, 0.0f};
        const float flat = std::sqrt((radio.x - p.x) * (radio.x - p.x) + (radio.z - p.z) * (radio.z - p.z));
        face(radio.x, radio.z);
        pitch_to(radio.x, chest.y, radio.z);
        // Both hands: the suppressed 9 mm alone needs ~6 body hits, which a
        // 90-tick window does not reliably allow, so the 12 ga joins in, and the
        // bot closes to shotgun range (or around cover) instead of standing off.
        // This keeps the interruption robust to one-ulp trajectory differences
        // rather than depending on a lucky head shot.
        c.fire_left = 1;
        c.fire = 1;
        const bool blocked = s.geometry().line_blocked(eye, chest);
        const bool close_in = (blocked && flat > 2.0f) || flat > 6.0f;
        // A caller on the floor above (the arcade roof) is right overhead and
        // behind a slab: standing still under it never clears the shot, so the
        // bot keeps running its objective route, which climbs into his sightline.
        const bool overhead = blocked && flat <= 2.0f;
        if (overhead) {
            // movement stays as the objective state machine set it
        } else if (close_in) {
            const float inv = flat > 1e-3f ? 1.0f / flat : 0.0f;
            c.move_x = (radio.x - p.x) * inv;
            c.move_z = (radio.z - p.z) * inv;
            if (blocked) {
                // A wall between her and the caller: walking straight at him
                // just slides along it. Greedy detour: of eight headings, take
                // the one whose 2.5 m probe is clear and ends nearest him,
                // preferring an end point with a clear shot.
                float best = 1.0e30f;
                for (uint32_t k = 0; k < 8; ++k) {
                    float sk, ck;
                    detmath::sincos(static_cast<float>(k) * 0.785398163f, sk, ck);
                    const Vec3 a{p.x, p.y + 0.5f, p.z, 0.0f};
                    const Vec3 b{p.x + sk * 2.5f, p.y + 0.5f, p.z + ck * 2.5f, 0.0f};
                    if (s.geometry().line_blocked(a, b)) continue;
                    const float dx = radio.x - b.x, dz = radio.z - b.z;
                    float score = std::sqrt(dx * dx + dz * dz);
                    if (!s.geometry().line_blocked({b.x, p.y + 1.55f, b.z, 0.0f}, chest)) score -= 3.0f;
                    if (score < best) { best = score; c.move_x = sk; c.move_z = ck; }
                }
            }
            c.sprint = 1;
        } else {
            c.move_x = 0.0f;
            c.move_z = 0.0f;
            c.sprint = 0;
        }
        c.crouch = 0;
    } else {
        // --- priority 2: return fire at close hostiles with line of sight --
        const auto& tf = s.world().pool<ecs::Transform>();
        float best_d = 11.0f, bx = 0.0f, by = 0.0f, bz = 0.0f;
        bool found = false;
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            if (!s.world().has<ecs::AgentState>(e)) continue;
            const auto* hp = s.world().get<ecs::Health>(e);
            if (!hp || hp->current <= 0.0f) continue;
            const float dx = tf.data[i].pos[0] - p.x, dz = tf.data[i].pos[2] - p.z;
            const float d = std::sqrt(dx * dx + dz * dz);
            const Vec3 eye{p.x, p.y + 1.55f, p.z, 0.0f};
            const Vec3 chest{tf.data[i].pos[0], tf.data[i].pos[1] + 1.15f, tf.data[i].pos[2], 0.0f};
            if (d < best_d && !s.geometry().line_blocked(eye, chest)) {
                best_d = d;
                found = true;
                bx = chest.x; by = chest.y; bz = chest.z;
            }
        }
        if (found) {
            face(bx, bz);
            pitch_to(bx, by, bz);
            c.fire_left = (t % 3 == 0) ? 1 : 0;
        }
    }
    if (s.player_health() < 65.0f) c.venom = 1;       // pop Venom under fire
    // pull down against the recoil springs (WS-4): the sim adds its current
    // offset to the aim, so the bot subtracts it to keep the sights on target
    c.aim_pitch -= s.recoil_pitch();
    c.aim_yaw -= s.recoil_yaw();
    return c;
}

int run_demo(const char* trace_path, const char* log_path, uint64_t max_ticks,
             int64_t save_at = -1, const char* save_path = nullptr,
             const std::vector<ConsoleRecord>& script = {}) {
    core::Config cfg;
    if (!cfg.load(kCfgPath)) return 1;
    auto sim_ptr = std::make_unique<sim::Simulation>();
    sim::Simulation& sim = *sim_ptr;
    if (!sim.init(cfg, kMissionPath)) {
        std::fprintf(stderr, "[demo] FAILED to load mission %s (run tools/gridc/gridc.py mission)\n", kMissionPath);
        return 1;
    }
    sim.set_trace_enabled(true, 2);

    CommandLog log;
    log.seed = 0x2B17DF00u;
    uint64_t t = 0;
    for (; t < max_ticks; ++t) {
        if (save_at >= 0 && sim.tick_count() == static_cast<uint64_t>(save_at)) {
            save::Info info;
            std::string err;
            if (!save::write_file(sim, save_path, &err, &info)) {
                std::fprintf(stderr, "[demo] save failed: %s\n", err.c_str());
                return 1;
            }
            std::printf("[DEMO] saved tick %llu -> %s (%llu bytes, %llu before packing) state_hash=%016llx files=0x%03x\n",
                        static_cast<unsigned long long>(info.tick), save_path,
                        static_cast<unsigned long long>(info.packed_bytes + save::kHeaderBytes),
                        static_cast<unsigned long long>(info.raw_bytes),
                        static_cast<unsigned long long>(info.state_hash), static_cast<unsigned>(info.winters_mask));
        }
        for (const ConsoleRecord& r : script) {
            if (r.tick != sim.tick_count()) continue;
            std::string reply;
            const bool ok = sim.console_line(r.line.c_str(), &reply);
            std::printf("[CONSOLE] tick %llu > %s : %s\n", static_cast<unsigned long long>(r.tick), r.line.c_str(),
                        reply.c_str());
            if (ok) log.console.push_back(r);
        }
        const sim::CommandFrame frame = scripted_frame(sim, t);
        log.frames.push_back(frame);
        sim.tick(frame);
        if (sim.mission().completed()) break;
    }
    log.final_hash = sim.state_hash();

    std::printf("\n[DEMO] Rainline infiltration finished at tick %llu\n", static_cast<unsigned long long>(sim.tick_count()));
    std::printf("[DEMO] player=(%.2f, %.2f, %.2f)  mission_completed=%d  objectives=%u/%u\n",
                static_cast<double>(sim.player_pos().x), static_cast<double>(sim.player_pos().y),
                static_cast<double>(sim.player_pos().z), static_cast<int>(sim.mission().completed()),
                sim.mission().done_count(), static_cast<unsigned>(sim.mission().objectives().size()));
    std::printf("[DEMO] heat_tier=%u alarm=%d destroyed_members=%u radio_interrupts=%u kills=%u\n",
                sim.heat_tier(), static_cast<int>(sim.alarm()), sim.graph().destroyed_count(),
                sim.stats().radio_interrupts, sim.stats().agents_killed);
    std::printf("[DEMO] state_hash=%016llx\n", static_cast<unsigned long long>(log.final_hash));
    {
        const ai::BeliefSummary bs = sim.belief().summary(sim.player_pos().x, sim.player_pos().z);
        std::printf("[DEMO] belief_hash=%016llx (%s kernel, %u cells of %.1f m, %u revisions, %u locked, %u suspect, "
                    "Kira's cell %.3f)\n",
                    static_cast<unsigned long long>(sim.belief_hash()), ai::belief_kernel_name(), bs.cells,
                    static_cast<double>(sim.belief().cell_m()), bs.updates, bs.locked, bs.suspect,
                    static_cast<double>(bs.kira));
    }
    sim.mission().print(stdout);

    if (write_trace(trace_path, sim, cfg)) {
        std::printf("[DEMO] trace -> %s (%zu samples, %zu events)\n", trace_path, sim.trace().size(),
                    sim.trace_events().size());
    }
    if (write_cmdlog(log_path, log)) {
        std::printf("[DEMO] command log -> %s (%zu frames)\n", log_path, log.frames.size());
    }
    return 0;
}

// Re-simulates a log at a given presentation frame rate and returns its hash.
uint64_t replay_at_fps(const core::Config& cfg, const CommandLog& log, int fps, uint64_t* out_ticks,
                       uint64_t* out_belief = nullptr) {
    auto sim_ptr = std::make_unique<sim::Simulation>();
    sim::Simulation& sim = *sim_ptr;
    sim.init(cfg, kMissionPath);
    sim.set_trace_enabled(false);

    time::Ticker ticker;
    ticker.set_hz(60, 1000);
    size_t cursor = 0, console_cursor = 0;
    const double frame_seconds = 1.0 / static_cast<double>(fps);
    while (cursor < log.frames.size()) {
        uint32_t n = ticker.ticks_for_frame(frame_seconds);
        if (n == 0) n = 1;         // a frame always advances at least one tick here
        for (uint32_t i = 0; i < n && cursor < log.frames.size(); ++i) {
            apply_console_records(sim, log, console_cursor);
            sim.tick(log.frames[cursor++]);
        }
    }
    if (out_ticks) *out_ticks = sim.tick_count();
    if (out_belief) *out_belief = sim.belief_hash();
    return sim.state_hash();
}

int run_replay(const char* log_path) {
    core::Config cfg;
    if (!cfg.load(kCfgPath)) return 1;
    CommandLog log;
    if (!read_cmdlog(log_path, log)) {
        std::fprintf(stderr, "[replay] cannot read '%s'\n", log_path);
        return 1;
    }
    std::printf("[REPLAY] %zu frames, %zu console lines, recorded hash=%016llx\n", log.frames.size(),
                log.console.size(), static_cast<unsigned long long>(log.final_hash));

    int failures = 0;
    const int rates[3] = {20, 60, 144};
    uint64_t first_belief = 0;
    for (int fps : rates) {
        uint64_t ticks = 0, belief = 0;
        const uint64_t h = replay_at_fps(cfg, log, fps, &ticks, &belief);
        if (fps == rates[0]) first_belief = belief;
        // the belief map is not in the state hash, so it is compared on its own
        const bool ok = (h == log.final_hash) && belief == first_belief;
        std::printf("[REPLAY] render %3d FPS -> %llu ticks, hash=%016llx belief_hash=%016llx  %s\n", fps,
                    static_cast<unsigned long long>(ticks), static_cast<unsigned long long>(h),
                    static_cast<unsigned long long>(belief), ok ? "IDENTICAL" : "MISMATCH");
        if (!ok) ++failures;
    }
    std::printf("[REPLAY] %s\n", failures == 0 ? "PASS - deterministic across frame rates"
                                               : "FAIL - determinism broken");
    return failures == 0 ? 0 : 2;
}

// Loads a .gsav and finishes the run with the frames a command log recorded
// from the save's tick on. The final hash must equal the log's: a mid-run save
// resumed is indistinguishable from never having stopped.
int run_resume(const char* save_path, const char* log_path) {
    CommandLog log;
    if (!read_cmdlog(log_path, log)) {
        std::fprintf(stderr, "[resume] cannot read '%s'\n", log_path);
        return 1;
    }
    auto sim_ptr = std::make_unique<sim::Simulation>();
    sim::Simulation& sim = *sim_ptr;
    save::Info info;
    std::string err;
    if (!save::read_file(sim, save_path, &err, &info)) {
        std::fprintf(stderr, "[resume] cannot load '%s': %s\n", save_path, err.c_str());
        return 1;
    }
    std::printf("[RESUME] %s: tick %llu, state_hash=%016llx verified, Winters Files 0x%03x, %s checkpoint\n",
                save_path, static_cast<unsigned long long>(info.tick), static_cast<unsigned long long>(info.state_hash),
                static_cast<unsigned>(info.winters_mask), sim.has_checkpoint() ? "with" : "no");
    if (info.tick > log.frames.size()) {
        std::fprintf(stderr, "[resume] the log has only %zu frames, the save is at tick %llu\n", log.frames.size(),
                     static_cast<unsigned long long>(info.tick));
        return 1;
    }
    sim.set_trace_enabled(false);
    size_t console_cursor = 0;
    while (console_cursor < log.console.size() && log.console[console_cursor].tick < info.tick) ++console_cursor;
    for (size_t i = static_cast<size_t>(info.tick); i < log.frames.size(); ++i) {
        apply_console_records(sim, log, console_cursor);
        sim.tick(log.frames[i]);
    }
    const uint64_t h = sim.state_hash();
    const bool same = h == log.final_hash;
    std::printf("[RESUME] ran %zu more ticks to tick %llu: state_hash=%016llx, log says %016llx  %s\n",
                log.frames.size() - static_cast<size_t>(info.tick), static_cast<unsigned long long>(sim.tick_count()),
                static_cast<unsigned long long>(h), static_cast<unsigned long long>(log.final_hash),
                same ? "IDENTICAL" : "MISMATCH");
    std::printf("[RESUME] belief_hash=%016llx\n", static_cast<unsigned long long>(sim.belief_hash()));
    std::printf("[RESUME] mission_completed=%d\n", static_cast<int>(sim.mission().completed()));
    return same ? 0 : 2;
}

int run_inspect() {
    core::Config cfg;
    if (!cfg.load(kCfgPath)) return 1;
    auto sim_ptr = std::make_unique<sim::Simulation>();
    sim::Simulation& sim = *sim_ptr;
    if (!sim.init(cfg, kMissionPath)) return 1;
    sim::CommandFrame c{};
    for (int i = 0; i < 120; ++i) sim.tick(c);
    sim.inspect(stdout);
    return 0;
}

int run_bench(uint64_t ticks) {
    core::Config cfg;
    if (!cfg.load(kCfgPath)) return 1;

    // Two honest measurements: an idle frame (worst-case cache-friendly floor)
    // and the scripted playthrough, which is the real combat load: alert AI,
    // projectiles in flight, structural solves, ATU on the map.
    auto bench = [&](bool scripted, uint64_t n) {
        auto sim_ptr = std::make_unique<sim::Simulation>();
        sim::Simulation& sim = *sim_ptr;
        if (!sim.init(cfg, kMissionPath)) return -1.0;
        sim.set_trace_enabled(false);
        const auto begin = std::chrono::steady_clock::now();
        sim::CommandFrame idle{};
        uint64_t ran = 0;
        for (uint64_t i = 0; i < n; ++i) {
            if (scripted && sim.mission().completed()) break;
            sim.tick(scripted ? scripted_frame(sim, i) : idle);
            ++ran;
        }
        const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        if (!scripted) sim.inspect(stdout);
        else std::printf("[BENCH] combat load: %llu ticks, completed=%d, objectives=%u/5, hp=%.0f, kills=%u, heat=%u\n",
                         static_cast<unsigned long long>(ran), static_cast<int>(sim.mission().completed()),
                         sim.mission().done_count(), static_cast<double>(sim.player_health()),
                         sim.stats().agents_killed, sim.heat_tier());
        return static_cast<double>(ran) / secs;
    };

    const double combat = bench(true, ticks);      // cold heap: real worst case
    const double idle = bench(false, ticks);
    std::printf("[BENCH] idle frame      : %.1f ticks/s (%.3f ms/tick)\n", idle, 1000.0 / idle);
    std::printf("[BENCH] scripted combat: %.1f ticks/s (%.3f ms/tick)  [%llu ticks]\n",
                combat, 1000.0 / combat, static_cast<unsigned long long>(ticks));
    std::printf("[BENCH] 1/60 s frame budget = 16.667 ms -> combat headroom %.1fx\n", 16.667 / (1000.0 / combat));
    return 0;
}

int run_selftest() {
    // The full unit/behaviour suite lives in tests/ (Catch2, run by ctest).
    // These are the boot assertions that must hold every single launch.
    int fails = 0;
    {
        time::TimeGroups tg{};
        tg.venom_active_mask = 0xFFFFFFFFu;
        tg.advance(1000);
        const bool ok = tg.world_subticks == 200 && tg.player_subticks == 650 && tg.tick == 1;
        std::printf("[%s] venom clock: world=%llu/1000 (0.20x), player=%llu/1000 (0.65x)\n",
                    ok ? "PASS" : "FAIL", static_cast<unsigned long long>(tg.world_subticks),
                    static_cast<unsigned long long>(tg.player_subticks));
        fails += ok ? 0 : 1;
    }
    {
        core::Config cfg;
        const bool ok = cfg.load(kCfgPath);
        std::printf("[%s] config loaded: %zu tunables, hash=%016llx\n", ok ? "PASS" : "FAIL", cfg.size(),
                    static_cast<unsigned long long>(cfg.hash()));
        fails += ok ? 0 : 1;
    }
    {
        core::Config cfg;
        cfg.load(kCfgPath);
        auto sim_ptr = std::make_unique<sim::Simulation>();
        sim::Simulation& sim = *sim_ptr;
        const bool ok = sim.init(cfg, kMissionPath);
        std::printf("[%s] simulation boot: %u agents, %u structural members, %u walkable nav cells\n",
                    ok ? "PASS" : "FAIL", sim.agent_count(), sim.graph().count(), sim.navmesh().walkable_count());
        fails += ok ? 0 : 1;
        if (ok) {
            sim::CommandFrame c{};
            for (int i = 0; i < 60; ++i) sim.tick(c);
            const uint64_t h1 = sim.state_hash();
            std::printf("[%s] one second simulated: hash=%016llx\n", h1 ? "PASS" : "FAIL",
                        static_cast<unsigned long long>(h1));
        }
    }
    {
        // 3B. Bayesian log-odds belief revision (ai/bayesian_ace_evaluator.hpp).
        // Sector 0: Kira on a hackable CCTV feed - empirical evidence, alpha 0.95.
        // Sector 1: one of Diamond's gangs fires a false-flag decoy - anecdotal, alpha 0.10.
        // Explicit checks, not assert(): release builds define NDEBUG.
        auto chunk_ptr = std::make_unique<ai::BayesianBeliefChunkSoA>();
        ai::BayesianBeliefChunkSoA& belief_chunk = *chunk_ptr;
        belief_chunk.log_odds_prior[0]    = ai::LOG_ODDS_SUSPICION_TRIGGER;   // P = 0.80
        belief_chunk.log_likelihood_ev[0] = ai::LOG_LR_9_TO_1;               // 9:1 empirical likelihood
        belief_chunk.alpha_trust_exp[0]   = ai::evidence_tier::ALPHA_EMPIRICAL;
        belief_chunk.log_odds_prior[1]    = ai::LOG_ODDS_PRIOR_NEUTRAL;       // P = 0.50
        belief_chunk.log_likelihood_ev[1] = ai::LOG_LR_9_TO_1;
        belief_chunk.alpha_trust_exp[1]   = ai::evidence_tier::ALPHA_ANECDOTAL;
        // every other hypothesis gets a spread of inputs (NaN, +-inf, signed zero,
        // the clamp and lock edges) so the scalar reference can be compared bit for bit
        const float edge[12] = {0.0f, -0.0f, 2.9444390f, 2.9444389f, -10.0f, 10.0f, 1.0e30f, -1.0e30f,
                                std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
                                -std::numeric_limits<float>::infinity(), 1.0e-40f};
        for (uint32_t i = 2; i < ai::kBeliefChunkCells; ++i) {
            belief_chunk.log_odds_prior[i] = edge[i % 12];
            belief_chunk.log_likelihood_ev[i] = edge[(i * 7u + 3u) % 12] * 0.5f;
            belief_chunk.alpha_trust_exp[i] = (i & 1u) ? 0.95f : 0.10f;
            belief_chunk.norm_bias_c[i] = edge[(i * 5u + 1u) % 12] * 0.25f;
        }
        ai::BayesianBeliefChunkSoA reference = belief_chunk;
        ai::update_bayesian_belief_chunk(belief_chunk);
        ai::update_bayesian_belief_chunk_scalar(reference);
        const bool same_bits = std::memcmp(&belief_chunk, &reference, sizeof reference) == 0;
        const bool lock = belief_chunk.threshold_passed[0] == 0xFFFFFFFFu;   // empirical sighting locks the ATU
        const bool damped = belief_chunk.threshold_passed[1] == 0x00000000u; // anecdotal noise damped to 0.2197
        const float steer = ai::compute_gang_diversion_steering_delta(belief_chunk.log_odds_prior[0], 10.0f);
        const bool ok = same_bits && lock && damped && belief_chunk.log_odds_prior[1] > 0.2196f &&
                        belief_chunk.log_odds_prior[1] < 0.2198f && steer > -0.15f && steer < -0.14f;
        std::printf("[%s] Bayesian log-odds AI (%s): empirical ATU lock=%.3f (%s), anecdotal decoy=%.3f (%s), "
                    "%s kernel %s the scalar reference bit for bit, gang diversion steer=%.3f\n",
                    ok ? "PASS" : "FAIL", ai::belief_kernel_name(),
                    static_cast<double>(belief_chunk.log_odds_prior[0]), lock ? "LOCKED" : "not locked",
                    static_cast<double>(belief_chunk.log_odds_prior[1]), damped ? "DAMPED" : "NOT DAMPED",
                    ai::belief_kernel_name(), same_bits ? "matches" : "DIFFERS FROM", static_cast<double>(steer));
        fails += ok ? 0 : 1;
    }
    std::printf("%s\n", fails == 0 ? "[SELFTEST] all boot checks passed." : "[SELFTEST] FAILURES PRESENT.");
    return fails == 0 ? 0 : 3;
}

// ===========================================================================
//  --inputtest - the input router's proof harness.
//
//  Feeds hand-written device streams (DualSense Edge over USB and BT, Xbox,
//  Switch Pro, keyboard+mouse, a touchscreen in both handedness modes, and
//  visionOS eyes+hands) through the real InputRouter and prints the resolved
//  profile, the action coverage and the resulting CommandFrame sequence.
//
//  With --dump it writes content/golden/input_routing.json: the fixture the
//  JavaScript Controls Lab is checked against, so the browser port and the
//  engine cannot silently disagree about what "fire" means.
// ===========================================================================
namespace {

[[nodiscard]] const char* q(float v, char* buf, size_t n) {
    std::snprintf(buf, n, "%.4f", static_cast<double>(v));
    return buf;
}

void dump_frame(std::FILE* f, const sim::CommandFrame& fr, bool last) {
    char a[24], b[24], c[24], d[24];
    std::fprintf(f,
        "{\"move_x\":%s,\"move_z\":%s,\"aim_yaw\":%s,\"aim_pitch\":%s,"
        "\"fire\":%u,\"fire_left\":%u,\"swap\":%u,\"crouch\":%u,\"sprint\":%u,"
        "\"venom\":%u,\"mount\":%u,\"interact\":%u}%s",
        q(fr.move_x, a, sizeof a), q(fr.move_z, b, sizeof b),
        q(fr.aim_yaw, c, sizeof c), q(fr.aim_pitch, d, sizeof d),
        fr.fire, fr.fire_left, fr.swap, fr.crouch, fr.sprint, fr.venom, fr.mount, fr.interact,
        last ? "" : ",");
}

void dump_raw_pad(std::FILE* f, const input::RawInput& in) {
    std::fprintf(f, "{\"kind\":\"pad\",\"buttons\":%u,\"axes\":[", in.buttons);
    for (uint32_t i = 0; i < 6; ++i) {
        char b[24];
        std::fprintf(f, "%s%s", i ? "," : "", q(in.axes[i], b, sizeof b));
    }
    // gyro is part of the router's contract (gyro aim), so the fixture has to
    // carry it; a fixture that omits an input the router reads cannot prove
    // the two implementations agree.
    std::fprintf(f, "],\"gyro\":[");
    for (uint32_t i = 0; i < 3; ++i) {
        char b[24];
        std::fprintf(f, "%s%s", i ? "," : "", q(in.gyro[i], b, sizeof b));
    }
    std::fprintf(f, "]}");
}

void dump_raw_keys(std::FILE* f, const input::RawInput& in) {
    char a[24], b[24];
    std::fprintf(f, "{\"kind\":\"keys\",\"keys\":%u,\"buttons\":%u,\"mouse_dx\":%s,\"mouse_dy\":%s}",
                 in.keys, in.buttons, q(in.mouse_dx, a, sizeof a), q(in.mouse_dy, b, sizeof b));
}

void dump_raw_touch(std::FILE* f, const input::RawInput& in) {
    char a[24], b[24];
    std::fprintf(f, "{\"kind\":\"touch\",\"screen_w\":%s,\"screen_h\":%s,\"pointers\":[",
                 q(in.screen_w, a, sizeof a), q(in.screen_h, b, sizeof b));
    for (uint8_t i = 0; i < in.pointer_count; ++i) {
        char x[24], y[24];
        std::fprintf(f, "%s{\"id\":%u,\"x\":%s,\"y\":%s,\"phase\":%u}", i ? "," : "",
                     in.pointer[i].id, q(in.pointer[i].x, x, sizeof x),
                     q(in.pointer[i].y, y, sizeof y), in.pointer[i].phase);
    }
    std::fprintf(f, "]}");
}

void dump_raw_xr(std::FILE* f, const input::RawInput& in) {
    char a[24], b[24], c[24], d[24], e[24];
    std::fprintf(f,
        "{\"kind\":\"xr\",\"pinch\":%u,\"pinch_left\":%u,\"pinch_count\":%u,"
        "\"gaze_yaw\":%s,\"gaze_pitch\":%s,\"hand_x\":%s,\"hand_y\":%s,\"hand_z\":%s}",
        in.pinch, in.pinch_left, in.pinch_count, q(in.gaze_yaw, a, sizeof a),
        q(in.gaze_pitch, b, sizeof b), q(in.hand_x, c, sizeof c),
        q(in.hand_y, d, sizeof d), q(in.hand_z, e, sizeof e));
}

struct Scenario {
    const char* name;
    input::DeviceDescriptor desc;
    const char* profile_hint;          // optional forced profile id
    void (*build)(input::RawInput* out, uint32_t i, uint32_t n);
    uint32_t   steps;
    input::Insets insets;
    bool       left_handed;
    float      screen_w, screen_h;
};

void build_dualsense(input::RawInput* out, uint32_t i, uint32_t n) {
    input::RawInput& in = out[i];
    in.kind = input::DeviceKind::DualSense;
    const float t = static_cast<float>(i) / static_cast<float>(n ? n : 1);
    in.axes[0] = (i < 2) ? 0.0f : 0.9f;                  // left stick right
    in.axes[1] = (i < 2) ? -0.9f : 0.0f;                 // then forward
    in.axes[2] = 0.0f;
    in.axes[3] = (i >= 3) ? 0.5f : 0.0f;                 // right stick down -> pitch down
    in.axes[4] = (i == 1 || i == 2) ? 0.7f : 0.0f;       // L2 tap (left weapon)
    in.axes[5] = (i >= 3) ? 0.8f : 0.0f;                 // R2 held
    in.gyro[1] = (i == 5) ? 0.4f : 0.0f;                 // yaw rate (gyro aim)
    in.buttons = 0;
    if (i == 4) in.buttons |= 1u << 3;                   // North -> swap (edge)
    if (i == 5) in.buttons |= 1u << 3;                   // still held -> no repeat
    (void)t;
}

void build_xbox(input::RawInput* out, uint32_t i, uint32_t n) {
    (void)n;
    input::RawInput& in = out[i];
    in.kind = input::DeviceKind::Xbox;
    in.axes[4] = (i == 0) ? 0.9f : 0.0f;                 // LT -> fire_left
    in.axes[5] = (i == 1) ? 0.9f : 0.0f;                 // RT -> fire
    in.buttons = (i == 2) ? (1u << 11) : 0u;             // R3 -> venom
}

void build_switch(input::RawInput* out, uint32_t i, uint32_t n) {
    (void)n;
    input::RawInput& in = out[i];
    in.kind = input::DeviceKind::SwitchPro;
    in.axes[1] = (i == 0) ? 1.0f : 0.0f;                 // stick fully back
    in.buttons = (i == 1) ? (1u << 8) : 0u;              // Back -> mount (edge)
}

void build_keys(input::RawInput* out, uint32_t i, uint32_t n) {
    (void)n;
    input::RawInput& in = out[i];
    in.kind = input::DeviceKind::KeyboardMouse;
    if (i == 0) in.keys = static_cast<uint16_t>(input::key::W | input::key::D);   // diagonal
    if (i == 1) in.keys = static_cast<uint16_t>(input::key::W | input::key::Shift);
    if (i == 2) in.keys = static_cast<uint16_t>(input::key::Space | input::key::V);
    if (i >= 3) in.keys = static_cast<uint16_t>(input::key::Q);                   // swap edge
    in.mouse_dx = (i == 1) ? 40.0f : 0.0f;
    in.mouse_dy = (i == 2) ? -25.0f : 0.0f;
    if (i == 3) in.buttons = 1u;    // left mouse button  -> left hand
    if (i == 4) in.buttons = 2u;    // right mouse button -> right hand
}

// Touch: thumb down in the movement zone, drag up-right, second finger on FIRE,
// then lift both. Exercises multi-touch, floating origin and button latching.
void build_touch(input::RawInput* out, uint32_t i, uint32_t n) {
    (void)n;
    input::RawInput& in = out[i];
    in.kind = input::DeviceKind::Touch;
    in.screen_w = 393.0f;
    in.screen_h = 852.0f;
    // zone layout for 393x852, insets 59/34, right-handed:
    //   stick zone x[24..158] y[353..794], look zone x[158..369]
    if (i == 0) {
        in.pointer_count = 1;
        in.pointer[0] = input::TouchPointIn{1, 90.0f, 700.0f, 0};
    } else if (i == 1) {
        in.pointer_count = 1;
        in.pointer[0] = input::TouchPointIn{1, 90.0f, 620.0f, 1};      // push up
    } else if (i == 2) {
        in.pointer_count = 2;
        in.pointer[0] = input::TouchPointIn{1, 90.0f, 620.0f, 1};
        in.pointer[1] = input::TouchPointIn{2, 300.0f, 760.0f, 0};     // FIRE
    } else if (i == 3) {
        in.pointer_count = 2;
        in.pointer[0] = input::TouchPointIn{1, 90.0f, 620.0f, 1};
        in.pointer[1] = input::TouchPointIn{2, 330.0f, 690.0f, 1};     // drag on look zone
    } else if (i == 4) {
        in.pointer_count = 2;
        in.pointer[0] = input::TouchPointIn{1, 90.0f, 620.0f, 2};      // lift stick
        in.pointer[1] = input::TouchPointIn{2, 330.0f, 690.0f, 1};
    } else {
        in.pointer_count = 2;
        in.pointer[0] = input::TouchPointIn{1, 90.0f, 620.0f, 2};
        in.pointer[1] = input::TouchPointIn{2, 330.0f, 690.0f, 2};
    }
}

void build_xr(input::RawInput* out, uint32_t i, uint32_t n) {
    (void)n;
    input::RawInput& in = out[i];
    in.kind = input::DeviceKind::XrHand;
    in.gaze_yaw = 0.35f;
    in.gaze_pitch = -0.12f;
    in.hand_x = (i == 0) ? 0.06f : 0.0f;
    in.hand_y = (i == 2) ? -0.32f : 0.0f;      // lowered -> crouch
    in.hand_z = (i == 3) ? 0.40f : 0.05f;      // pushed forward -> sprint
    in.pinch = (i == 1 || i == 3) ? 1 : 0;
    in.pinch_left = (i == 1) ? 1 : 0;
    in.pinch_count = (i == 4) ? 2 : 0;         // double tap -> swap
}

int run_inputtest(const char* dump_path) {
    input::DeviceDatabase db;
    if (!db.load(kProfilePath)) {
        std::fprintf(stderr, "[inputtest] FAILED to load %s\n", kProfilePath);
        return 1;
    }
    std::printf("[INPUT] %u profiles loaded from content/data/input_profiles.cfg\n", db.count());

    // ---- 1. every profile must reach every action -------------------------
    uint32_t full = 0;
    for (uint32_t i = 0; i < db.count(); ++i) {
        const input::DeviceProfile& p = db.at(i);
        const uint32_t cov = input::profile_coverage(p);
        if (cov == input::kAllActions) ++full;
        std::printf("  %-30s %-12s %-9s coverage 0x%03X %s\n", p.id, input::kind_name(p.kind),
                    input::scheme_name(p.scheme), cov,
                    cov == input::kAllActions ? "FULL" : "INCOMPLETE");
    }
    std::printf("[INPUT] %u/%u profiles bind all 10 actions\n", full, db.count());

    // ---- 2. resolution: the same pad over USB and BT must land on one profile
    struct Probe { input::DeviceDescriptor d; const char* expect; };
    input::DeviceDescriptor ds;
    ds.vid = 0x054c; ds.pid = 0x0df2; ds.bus = input::Bus::Usb;
    std::snprintf(ds.name, sizeof ds.name, "DualSense Edge Wireless Controller");
    input::DeviceDescriptor ds_bt = ds;
    ds_bt.bus = input::Bus::Bluetooth;
    std::snprintf(ds_bt.name, sizeof ds_bt.name, "Wireless Controller");
    input::DeviceDescriptor xx;
    xx.vid = 0x045e; xx.pid = 0x0b12; xx.bus = input::Bus::Bluetooth;
    std::snprintf(xx.name, sizeof xx.name, "Xbox Wireless Controller");
    input::DeviceDescriptor unk;
    unk.vid = 0x9999; unk.pid = 0x0001; std::snprintf(unk.name, sizeof unk.name, "Mystery Pad");
    unk.standard_mapping = true;
    input::DeviceDescriptor touch;
    touch.hinted_kind = input::DeviceKind::Touch;
    std::snprintf(touch.name, sizeof touch.name, "Touch");
    const Probe probes[] = {
        {ds, "dualsense-edge-playstation-5"},
        {ds_bt, "dualsense-edge-playstation-5"},
        {xx, "xbox-series"},
        {unk, "generic-standard-gamepad"},
        {touch, "touch-handset"},
    };
    for (const Probe& pr : probes) {
        const input::DeviceProfile* r = db.resolve(pr.d);
        const bool ok = r && input::ieq(r->id, pr.expect);
        std::printf("  resolve %-34s -> %-30s %s\n", pr.d.name, r ? r->id : "NULL", ok ? "OK" : "MISMATCH");
    }

    // ---- 3. route real streams -------------------------------------------
    static input::RawInput raw[12];
    const Scenario scen[] = {
        {"dualsense-edge-usb", ds, nullptr, build_dualsense, 7, {}, false, 393.0f, 852.0f},
        {"xbox-series", xx, nullptr, build_xbox, 4, {}, false, 0.0f, 0.0f},
        {"switch-pro", {}, nullptr, build_switch, 3, {}, false, 0.0f, 0.0f},
        {"keyboard-mouse", {}, "keyboard-mouse", build_keys, 5, {}, false, 0.0f, 0.0f},
        {"touch-iphone-right", {}, "touch-handset", build_touch, 6, {0, 59, 0, 34}, false, 393.0f, 852.0f},
        {"xr-visionos", {}, "xr-hands-visionos", build_xr, 5, {}, false, 0.0f, 0.0f},
    };
    // switch-pro has no VID/PID in the descriptor: give it the real ones
    input::DeviceDescriptor sw = scen[2].desc;
    sw.vid = 0x057e; sw.pid = 0x2009; sw.bus = input::Bus::Usb;
    std::snprintf(sw.name, sizeof sw.name, "Nintendo Switch Pro Controller");
    const Scenario scen2[] = {
        {scen[0].name, scen[0].desc, scen[0].profile_hint, scen[0].build, scen[0].steps, {}, false, 393.0f, 852.0f},
        {scen[1].name, scen[1].desc, scen[1].profile_hint, scen[1].build, scen[1].steps, {}, false, 0.0f, 0.0f},
        {scen[2].name, sw, scen[2].profile_hint, scen[2].build, scen[2].steps, {}, false, 0.0f, 0.0f},
        {scen[3].name, scen[3].desc, scen[3].profile_hint, scen[3].build, scen[3].steps, {}, false, 0.0f, 0.0f},
        {scen[4].name, scen[4].desc, scen[4].profile_hint, scen[4].build, scen[4].steps, scen[4].insets, false, 393.0f, 852.0f},
        {scen[5].name, scen[5].desc, scen[5].profile_hint, scen[5].build, scen[5].steps, {}, false, 0.0f, 0.0f},
    };

    std::FILE* js = nullptr;
    if (dump_path) {
        ensure_parent_dir(dump_path);
        js = std::fopen(dump_path, "wb");
        if (!js) { std::fprintf(stderr, "[inputtest] cannot write %s\n", dump_path); return 1; }
        std::fprintf(js, "{\n  \"format\": \"gridfall-input-routing-1\",\n  \"profiles\": [\n");
        for (uint32_t i = 0; i < db.count(); ++i) {
            const input::DeviceProfile& p = db.at(i);
            std::fprintf(js, "    {\"id\":\"%s\",\"kind\":\"%s\",\"scheme\":\"%s\",\"coverage\":%u}%s\n",
                         p.id, input::kind_name(p.kind), input::scheme_name(p.scheme),
                         input::profile_coverage(p), i + 1 < db.count() ? "," : "");
        }
        std::fprintf(js, "  ],\n  \"scenarios\": [\n");
    }

    for (size_t si = 0; si < sizeof scen2 / sizeof scen2[0]; ++si) {
        const Scenario& sc = scen2[si];
        const input::DeviceProfile* prof = nullptr;
        if (sc.profile_hint) prof = db.find_id(sc.profile_hint);
        if (!prof) prof = db.resolve(sc.desc);
        if (!prof) { std::fprintf(stderr, "[inputtest] %s: no profile\n", sc.name); return 1; }

        input::InputRouter router;
        router.configure(*prof);
        if (prof->scheme == input::Scheme::Touch) {
            router.set_layout(input::make_touch_layout(sc.screen_w, sc.screen_h, sc.insets, sc.left_handed));
        }
        std::printf("\n[INPUT] scenario %s -> %s (%s)\n", sc.name, prof->id, input::scheme_name(prof->scheme));

        for (uint32_t i = 0; i < sc.steps; ++i) raw[i] = input::RawInput{};
        sc.build(raw, 0, sc.steps);
        // build() writes one entry per index; call it per step
        for (uint32_t i = 0; i < sc.steps; ++i) sc.build(raw, i, sc.steps);

        if (js) {
            std::fprintf(js, "    {\"name\":\"%s\",\"profile\":\"%s\",\"scheme\":\"%s\",", sc.name, prof->id,
                         input::scheme_name(prof->scheme));
            if (prof->scheme == input::Scheme::Touch) {
                std::fprintf(js,
                    "\"screen\":[%.1f,%.1f],\"insets\":[%.1f,%.1f,%.1f,%.1f],\"left_handed\":%s,",
                    static_cast<double>(sc.screen_w), static_cast<double>(sc.screen_h),
                    static_cast<double>(sc.insets.left), static_cast<double>(sc.insets.top),
                    static_cast<double>(sc.insets.right), static_cast<double>(sc.insets.bottom),
                    sc.left_handed ? "true" : "false");
            }
            std::fprintf(js, "\"inputs\":[\n");
        }

        for (uint32_t i = 0; i < sc.steps; ++i) {
            const sim::CommandFrame fr = router.poll(raw[i], 1.0f / 60.0f);
            char a[24], b[24], c[24], d[24];
            std::printf("  step %u move=(%s,%s) fire=%u/%u swap=%u crouch=%u sprint=%u venom=%u "
                        "mount=%u interact=%u yaw=%s pitch=%s\n",
                        i, q(fr.move_x, a, sizeof a), q(fr.move_z, b, sizeof b),
                        fr.fire, fr.fire_left, fr.swap, fr.crouch, fr.sprint, fr.venom,
                        fr.mount, fr.interact, q(fr.aim_yaw, c, sizeof c), q(fr.aim_pitch, d, sizeof d));
            if (js) {
                std::fprintf(js, "      {\"raw\":");
                switch (prof->scheme) {
                    case input::Scheme::Touch: dump_raw_touch(js, raw[i]); break;
                    case input::Scheme::Xr:    dump_raw_xr(js, raw[i]); break;
                    case input::Scheme::KeyMouse: dump_raw_keys(js, raw[i]); break;
                    default: dump_raw_pad(js, raw[i]); break;
                }
                std::fprintf(js, ",\"frame\":");
                dump_frame(js, fr, true);
                std::fprintf(js, "}%s\n", i + 1 < sc.steps ? "," : "");
            }
        }
        if (js) std::fprintf(js, "    ]}%s\n", si + 1 < sizeof scen2 / sizeof scen2[0] ? "," : "");
    }
    if (js) {
        std::fprintf(js, "  ]\n}\n");
        std::fclose(js);
        std::printf("\n[INPUT] fixture -> %s\n", dump_path);
    }
    return full == db.count() ? 0 : 1;
}

// ---------------------------------------------------------------------------
//  --hidtest - DualSense output/input reports as a golden fixture
//
//  The studio's WebHID path re-implements the output encoder in JavaScript;
//  this mode writes the bytes the C++ driver produces for a fixed set of game
//  states so tools/ci/check_transport.js can demand byte-for-byte equality,
//  and so the decoder side can be checked against the same input reports.
// ---------------------------------------------------------------------------
void hex_bytes(std::FILE* f, const uint8_t* p, uint32_t n) {
    std::fputc('"', f);
    for (uint32_t i = 0; i < n; ++i) std::fprintf(f, "%02x", p[i]);
    std::fputc('"', f);
}

int run_hidtest(const char* dump_path) {
    namespace tp = input::transport;
    using ballistics::WeaponId;
    struct OutCase {
        const char* name;
        bool venom, radio;
        uint32_t tier, tick;
        uint8_t player;
        WeaponId left, right;
        input::HapticMix mix;
    };
    const OutCase outs[] = {
        {"idle_noir",          false, false, 0,  0, 0, WeaponId::CqcBlade,        WeaponId::CqcBlade,        {0, 0}},
        {"pistols_quiet",      false, false, 1,  7, 0, WeaponId::Suppressed9mm,   WeaponId::Suppressed9mm,   {0, 40}},
        {"carbine_venom_peak", true,  false, 3,  0, 0, WeaponId::Suppressed9mm,   WeaponId::Carbine800,      {180, 220}},
        {"carbine_venom_low",  true,  false, 3, 24, 0, WeaponId::Suppressed9mm,   WeaponId::Carbine800,      {180, 220}},
        {"radio_amber_mid",    false, true,  2,  8, 1, WeaponId::Breacher12ga,    WeaponId::Suppressed9mm,   {60, 0}},
        {"atu_crimson",        false, false, 6,  5, 2, WeaponId::Grenade40mm,     WeaponId::Breacher12ga,    {255, 255}},
        {"charge_player4",     false, true,  6, 13, 3, WeaponId::StructuralCharge, WeaponId::Carbine800,     {10, 90}},
    };
    struct InCase {
        const char* name;
        input::Bus bus;
        bool edge;
        tp::PadSnapshot pad;
        uint8_t seq;
    };
    tp::PadSnapshot fwd;  fwd.ly = 0; fwd.r2 = 255;
    tp::PadSnapshot mix_pad; mix_pad.lx = 200; mix_pad.ly = 60; mix_pad.rx = 10; mix_pad.ry = 250; mix_pad.l2 = 90;
    mix_pad.buttons = (1u << tp::w3c::West) | (1u << tp::w3c::R3) | (1u << tp::w3c::DUp) | (1u << tp::w3c::DLeft) |
                      (1u << tp::w3c::Start);
    mix_pad.gyro[0] = -32; mix_pad.gyro[1] = 8; mix_pad.accel[1] = 8192;   // -2 and 0.5 deg/s, 1 g
    tp::PadSnapshot paddles; paddles.buttons = (1u << tp::w3c::Paddle1) | (1u << tp::w3c::Paddle4) | (1u << tp::w3c::Guide);
    const InCase ins[] = {
        {"usb_forward_fire", input::Bus::Usb, false, fwd, 0},
        {"bt_forward_fire",  input::Bus::Bluetooth, false, fwd, 3},
        {"usb_mixed",        input::Bus::Usb, false, mix_pad, 0},
        {"bt_mixed",         input::Bus::Bluetooth, false, mix_pad, 9},
        {"usb_edge_paddles", input::Bus::Usb, true, paddles, 0},
    };

    std::FILE* js = nullptr;
    if (dump_path) {
        js = std::fopen(dump_path, "wb");
        if (!js) { std::fprintf(stderr, "[hidtest] cannot write %s\n", dump_path); return 1; }
        std::fprintf(js, "{\n  \"format\": \"gridfall-hid-golden-1\",\n  \"outputs\": [\n");
    }
    int failures = 0;
    const uint32_t n_out = sizeof outs / sizeof outs[0];
    for (uint32_t i = 0; i < n_out; ++i) {
        const OutCase& c = outs[i];
        input::ControllerState st;
        st.venom_active = c.venom; st.radio_window_active = c.radio; st.heat_tier = c.tier;
        st.tick = c.tick; st.player_index = c.player;
        tp::DualSenseSession usb, bt;
        usb.reset(input::Bus::Usb, false);
        bt.reset(input::Bus::Bluetooth, false);
        bt.out_seq = static_cast<uint8_t>(i & 0x0F);
        const uint8_t seq = bt.out_seq;
        const uint32_t nu = usb.build_output(st, c.left, c.right, c.mix);
        const uint32_t nb = bt.build_output(st, c.left, c.right, c.mix);
        tp::OutputView vu, vb;
        const bool ok = tp::parse_output_report(usb.last_out, nu, vu) == tp::Decode::Ok &&
                        tp::parse_output_report(bt.last_out, nb, vb) == tp::Decode::Ok &&
                        std::memcmp(&usb.last_out[1], &bt.last_out[3], 47) == 0;
        if (!ok) ++failures;
        std::printf("[HID] %-20s usb %uB bt %uB seq %u  lightbar %3u,%3u,%3u  R2 0x%02x L2 0x%02x  %s\n", c.name, nu, nb,
                    seq, vu.led_r, vu.led_g, vu.led_b, vu.trigger_right[0], vu.trigger_left[0], ok ? "ok" : "MISMATCH");
        if (js) {
            std::fprintf(js, "    {\"name\":\"%s\",\"state\":{\"venom\":%d,\"radio\":%d,\"tier\":%u,\"tick\":%u,\"player\":%u},"
                             "\"left\":%u,\"right\":%u,\"bass\":%u,\"snap\":%u,\"seq\":%u,\"usb\":",
                         c.name, c.venom ? 1 : 0, c.radio ? 1 : 0, c.tier, c.tick, c.player,
                         static_cast<unsigned>(c.left), static_cast<unsigned>(c.right), c.mix.bass, c.mix.snap, seq);
            hex_bytes(js, usb.last_out, nu);
            std::fprintf(js, ",\"bt\":");
            hex_bytes(js, bt.last_out, nb);
            std::fprintf(js, "}%s\n", i + 1 < n_out ? "," : "");
        }
    }
    if (js) std::fprintf(js, "  ],\n  \"inputs\": [\n");
    const uint32_t n_in = sizeof ins / sizeof ins[0];
    for (uint32_t i = 0; i < n_in; ++i) {
        const InCase& c = ins[i];
        uint8_t rep[tp::kDsInputBtSize];
        const uint32_t n = tp::encode_dualsense_input(rep, c.pad, c.bus, c.seq);
        input::RawInput raw{};
        const tp::Decode d = tp::decode_dualsense(rep, n, c.edge, raw);
        if (d != tp::Decode::Ok) ++failures;
        std::printf("[HID] %-20s %uB -> %s buttons 0x%06x LX %.3f LY %.3f\n", c.name, n, tp::decode_name(d),
                    raw.buttons, static_cast<double>(raw.axes[0]), static_cast<double>(raw.axes[1]));
        if (js) {
            std::fprintf(js, "    {\"name\":\"%s\",\"edge\":%d,\"report\":", c.name, c.edge ? 1 : 0);
            hex_bytes(js, rep, n);
            std::fprintf(js, ",\"buttons\":%u,\"axes\":[", raw.buttons);
            for (int a = 0; a < 6; ++a) {
                char b[24];
                std::fprintf(js, "%s%s", a ? "," : "", q(raw.axes[a], b, sizeof b));
            }
            std::fprintf(js, "],\"gyro\":[");
            for (int a = 0; a < 3; ++a) {
                char b[24];
                std::fprintf(js, "%s%s", a ? "," : "", q(raw.gyro[a], b, sizeof b));
            }
            std::fprintf(js, "]}%s\n", i + 1 < n_in ? "," : "");
        }
    }
    if (js) {
        std::fprintf(js, "  ]\n}\n");
        std::fclose(js);
        std::printf("[HID] fixture -> %s\n", dump_path);
    }
    std::printf("[HID] %s: %u output states x 2 transports, %u input reports\n", failures ? "FAILED" : "PASS", n_out, n_in);
    return failures ? 1 : 0;
}

// ---------------------------------------------------------------------------
//  --input-probe [seconds] - open the real devices on this machine and show
//  what the router makes of them. A DualSense also gets output reports that
//  walk through the lightbar states and trigger effects, so a tester can feel
//  every profile. This is the one mode that touches hardware; it reads the
//  wall clock only to pace itself (launch layer, not simulation).
// ---------------------------------------------------------------------------
#if defined(__linux__) || defined(_WIN32)
void probe_sleep_ms(unsigned ms) {
#if defined(_WIN32)
    ::Sleep(ms);
#else
    struct timespec ts;
    ts.tv_sec = static_cast<time_t>(ms / 1000u);
    ts.tv_nsec = static_cast<long>((ms % 1000u) * 1000000u);
    nanosleep(&ts, nullptr);
#endif
}

void probe_state_for(uint32_t tick, input::ControllerState& st, ballistics::WeaponId& left, ballistics::WeaponId& right) {
    // 2 s per stage: noir/pistols, venom/carbine, radio/breacher, top-tier/grenade
    const uint32_t stage = (tick / 120u) % 4u;
    st = input::ControllerState{};
    st.tick = tick;
    st.venom_active = stage == 1;
    st.radio_window_active = stage == 2;
    st.heat_tier = stage == 3 ? 6u : 1u;
    using ballistics::WeaponId;
    const WeaponId lefts[4] = {WeaponId::Suppressed9mm, WeaponId::Suppressed9mm, WeaponId::Breacher12ga, WeaponId::Grenade40mm};
    const WeaponId rights[4] = {WeaponId::Suppressed9mm, WeaponId::Carbine800, WeaponId::Suppressed9mm, WeaponId::StructuralCharge};
    left = lefts[stage];
    right = rights[stage];
}
#endif

int run_input_probe(double seconds) {
    input::DeviceDatabase db;
    if (!db.load(kProfilePath)) { std::fprintf(stderr, "[probe] cannot load %s\n", kProfilePath); return 1; }
    const uint32_t total_ticks = static_cast<uint32_t>(seconds * 60.0);
    auto print_frame = [](const char* who, const sim::CommandFrame& f) {
        std::printf("  %-28s move=(%+.2f,%+.2f) aim=(%+.2f,%+.2f) fire=%u/%u swap=%u crouch=%u sprint=%u venom=%u mount=%u interact=%u\n",
                    who, static_cast<double>(f.move_x), static_cast<double>(f.move_z), static_cast<double>(f.aim_yaw),
                    static_cast<double>(f.aim_pitch), f.fire, f.fire_left, f.swap, f.crouch, f.sprint, f.venom, f.mount, f.interact);
    };
#if defined(__linux__)
    namespace lx = input::transport::linux_io;
    static lx::Inventory inv;
    const uint32_t n = inv.scan();
    std::printf("[probe] linux: %u evdev node(s), %u DualSense hidraw node(s)%s\n", inv.evdev_count, inv.hidraw_count,
                inv.denied ? " - some nodes denied: install content/data/70-gridfall-input.rules" : "");
    if (n == 0) { std::printf("[probe] no readable input devices on this host\n"); return 0; }
    static input::InputRouter routers[lx::Inventory::kMax * 2];
    for (uint32_t i = 0; i < inv.hidraw_count; ++i) {
        const input::DeviceProfile* p = db.resolve(inv.hidraw[i].desc);
        routers[i].configure(*p);
        std::printf("  hidraw %-34s %04x:%04x -> %s\n", inv.hidraw[i].desc.name, inv.hidraw[i].desc.vid, inv.hidraw[i].desc.pid, p->id);
    }
    for (uint32_t i = 0; i < inv.evdev_count; ++i) {
        input::DeviceDescriptor d = inv.evdev[i].desc;
        const input::DeviceProfile* p = db.resolve(d);
        routers[lx::Inventory::kMax + i].configure(*p);
        std::printf("  evdev  %-34s %04x:%04x -> %s\n", d.name, d.vid, d.pid, p->id);
    }
    sim::CommandFrame last[lx::Inventory::kMax * 2] = {};
    for (uint32_t t = 0; t < total_ticks; ++t) {
        for (uint32_t i = 0; i < inv.hidraw_count; ++i) {
            inv.hidraw[i].pump();
            const sim::CommandFrame f = routers[i].poll(inv.hidraw[i].session.state, 1.0f / 60.0f);
            if (!(f == last[i])) { print_frame(inv.hidraw[i].desc.name, f); last[i] = f; }
            input::ControllerState st; ballistics::WeaponId l, r;
            probe_state_for(t, st, l, r);
            if (t % 2 == 0) inv.hidraw[i].send_output(st, l, r, {});
        }
        for (uint32_t i = 0; i < inv.evdev_count; ++i) {
            inv.evdev[i].pump();
            input::RawInput raw{};
            inv.evdev[i].dec.take(raw);
            const sim::CommandFrame f = routers[lx::Inventory::kMax + i].poll(raw, 1.0f / 60.0f);
            if (!(f == last[lx::Inventory::kMax + i])) { print_frame(inv.evdev[i].desc.name, f); last[lx::Inventory::kMax + i] = f; }
        }
        probe_sleep_ms(16);
    }
    inv.close_all();
    return 0;
#elif defined(_WIN32)
    namespace w = input::transport::win32;
    static w::RawInputHub hub;
    if (!hub.start(nullptr)) { std::fprintf(stderr, "[probe] RegisterRawInputDevices failed\n"); return 1; }
    std::printf("[probe] windows: raw input registered; XInput %s\n", hub.xinput.api.get_state ? "loaded" : "not available");
    input::InputRouter km, xr[4], ds[w::RawInputHub::kMaxPads];
    km.configure(*db.find_id("keyboard-mouse"));
    for (auto& r : xr) r.configure(*db.find_id("xbox-series"));
    uint32_t configured = 0;
    sim::CommandFrame last_km{}, last_x[4] = {}, last_ds[w::RawInputHub::kMaxPads] = {};
    for (uint32_t t = 0; t < total_ticks; ++t) {
        hub.pump();
        input::RawInput raw{};
        hub.km.take(raw);
        const sim::CommandFrame f = km.poll(raw, 1.0f / 60.0f);
        if (!(f == last_km)) { print_frame("keyboard + mouse", f); last_km = f; }
        for (DWORD s = 0; s < 4; ++s) {
            if (!hub.xinput.connected[s]) continue;
            const sim::CommandFrame fx = xr[s].poll(hub.xinput.state[s], 1.0f / 60.0f);
            if (!(fx == last_x[s])) { print_frame("xinput pad", fx); last_x[s] = fx; }
        }
        for (uint32_t i = 0; i < hub.pad_count; ++i) {
            if (i >= configured) { ds[i].configure(*db.resolve(hub.pads[i].desc)); configured = i + 1; }
            const sim::CommandFrame fd = ds[i].poll(hub.pads[i].session.state, 1.0f / 60.0f);
            if (!(fd == last_ds[i])) { print_frame(hub.pads[i].desc.name, fd); last_ds[i] = fd; }
            input::ControllerState st; ballistics::WeaponId l, r;
            probe_state_for(t, st, l, r);
            if (t % 2 == 0) hub.pads[i].send_output(st, l, r, {});
        }
        probe_sleep_ms(16);
    }
    hub.stop();
    return 0;
#else
    (void)total_ticks; (void)print_frame;
    std::printf("[probe] no native input transport on this platform (the web build uses the Gamepad API / WebHID)\n");
    return 0;
#endif
}

#if defined(__GNUC__)
__attribute__((format(printf, 2, 3)))
#endif
void appendf(std::string& s, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    s += buf;
}

// --audiotest [--dump file]: the cross-language acoustics golden (WS-6). Builds
// Rainline, evaluates a fixed grid of source/listener pairs for every sound
// kind - before and after two structural members fall (portals open) - and
// writes the boxes, the tables and every Result. tools/ci/check_audio.js runs
// the studio's JavaScript port over the same boxes and must agree.
int run_audiotest(const char* dump_path) {
    core::Config cfg;
    if (!cfg.load(kCfgPath)) return 1;
    auto sim_ptr = std::make_unique<sim::Simulation>();
    sim::Simulation& sim = *sim_ptr;
    if (!sim.init(cfg, kMissionPath)) return 1;
    sim.set_trace_enabled(false);
    std::string out;
    const world::GeometryWorld& geo = sim.geometry();
    appendf(out, "{\"version\":1,\"mission\":\"%s\",\n\"materials\":[", kMissionPath);
    for (size_t i = 0; i < audio::kMaterials.size(); ++i) {
        const audio::MaterialAcoustics& m = audio::kMaterials[i];
        appendf(out, "[%.1f,%.9f,%.9f,%.1f,%.3f]%s", static_cast<double>(m.loss_db), static_cast<double>(m.trans),
            static_cast<double>(m.trans_lf), static_cast<double>(m.cutoff_hz), static_cast<double>(m.absorption),
            i + 1 < audio::kMaterials.size() ? "," : "");
    }
    appendf(out, "],\n\"sounds\":[");
    for (size_t i = 0; i < audio::kSounds.size(); ++i) {
        const audio::SoundSpec& sp = audio::kSounds[i];
        appendf(out, "[%.3f,%.3f,%.1f,%u,%u]%s", static_cast<double>(sp.level), static_cast<double>(sp.lfe),
            static_cast<double>(sp.lfe_hz), static_cast<unsigned>(sp.ducks), static_cast<unsigned>(sp.delay_sub),
            i + 1 < audio::kSounds.size() ? "," : "");
    }
    appendf(out, "],\n\"boxes\":[");
    for (uint32_t i = 0; i < geo.count(); ++i) {
        const Vec3 mn = geo.box_min(i), mx = geo.box_max(i);
        appendf(out, "[%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%u,%u]%s", static_cast<double>(mn.x), static_cast<double>(mn.y),
            static_cast<double>(mn.z), static_cast<double>(mx.x), static_cast<double>(mx.y), static_cast<double>(mx.z),
            static_cast<unsigned>(geo.material(i)), static_cast<unsigned>(geo.box_flags(i)), i + 1 < geo.count() ? "," : "");
    }
    appendf(out, "],\n\"portals\":[");
    {
        const auto& P = sim.acoustics().portals();
        for (size_t i = 0; i < P.size(); ++i) appendf(out, "%u%s", P[i], i + 1 < P.size() ? "," : "");
    }
    appendf(out, "],\n\"phases\":[");
    // a 6 x 4 grid of points across the sector at ear / muzzle heights (offsets
    // chosen off the greybox's 0.1 m grid, so no point sits on a box face)
    std::vector<Vec3> pts;
    for (int zi = 0; zi < 4; ++zi)
        for (int xi = 0; xi < 6; ++xi)
            pts.push_back({-17.93f + 7.17f * static_cast<float>(xi), 1.53f + 0.21f * static_cast<float>((xi + zi) % 3),
                           -10.37f + 6.91f * static_cast<float>(zi), 0.0f});
    const audio::Sound kinds[] = {audio::Sound::Gunshot, audio::Sound::Suppressed, audio::Sound::Explosion,
                                  audio::Sound::Collapse, audio::Sound::Heartbeat, audio::Sound::Radio};
    for (int phase = 0; phase < 2; ++phase) {
        if (phase == 1) {
            // two members fall: openings appear in the arcade and the perimeter
            sim.damage_member(0, 1.0e7f);
            if (sim.graph().count() > 3) sim.damage_member(3, 1.0e7f);
        }
        appendf(out, "%s{\"inactive\":[", phase ? ",\n" : "");
        bool first = true;
        for (uint32_t i = 0; i < geo.count(); ++i) {
            if (geo.active(i)) continue;
            appendf(out, "%s%u", first ? "" : ",", i);
            first = false;
        }
        appendf(out, "],\"portals\":[");
        {
            const auto& P = sim.acoustics().portals();
            for (size_t i = 0; i < P.size(); ++i) appendf(out, "%u%s", P[i], i + 1 < P.size() ? "," : "");
        }
        appendf(out, "],\"cases\":[\n");
        uint32_t n = 0;
        for (size_t a = 0; a < pts.size(); ++a) {
            for (size_t b = a + 1; b < pts.size(); b += 5) {
                const audio::Sound k = kinds[(a + b) % 6];
                const audio::Result r = sim.acoustics().evaluate(geo, pts[a], pts[b], k);
                appendf(out, "%s[%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%u,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%u,%u,%d]", n ? ",\n" : "",
                    static_cast<double>(pts[a].x), static_cast<double>(pts[a].y), static_cast<double>(pts[a].z),
                    static_cast<double>(pts[b].x), static_cast<double>(pts[b].y), static_cast<double>(pts[b].z),
                    static_cast<unsigned>(k), static_cast<double>(r.direct_gain), static_cast<double>(r.occluded_lowpass_hz),
                    static_cast<double>(r.room_size_reverb_decay), static_cast<double>(r.lfe_sub_gain),
                    static_cast<double>(r.lfe_hz), static_cast<double>(r.distance), static_cast<unsigned>(r.path),
                    static_cast<unsigned>(r.walls), r.portal_box == world::kNoBox ? -1 : static_cast<int>(r.portal_box));
                ++n;
            }
        }
        appendf(out, "]}");
    }
    appendf(out, "]}\n");
    std::printf("[audiotest] %u boxes, %zu portal candidates\n", geo.count(), sim.acoustics().portals().size());
    if (dump_path) {
        FILE* f = std::fopen(dump_path, "wb");
        if (!f) { std::fprintf(stderr, "[audiotest] cannot write %s\n", dump_path); return 1; }
        std::fwrite(out.data(), 1, out.size(), f);
        std::fclose(f);
        std::printf("[audiotest] wrote %s (%zu B)\n", dump_path, out.size());
    }
    return 0;
}

} // namespace

void usage() {
    std::printf(
        "GRIDFALL / Scorpion Venom Engine - M0+M1 runtime\n"
        "  gridfall_runtime                        interactive session (no window flash)\n"
        "  gridfall_runtime --selftest             boot assertions only\n"
        "  gridfall_runtime --demo [--trace out.json] [--log out.cmdlog] [--ticks N]\n"
        "  gridfall_runtime --replay <file.cmdlog>\n"
        "  gridfall_runtime --demo --save-at T [--save out.gsav]   also write a .gsav at tick T\n"
        "  gridfall_runtime --demo --console \"T:set_heat 5\" ...   dev console lines (logged, replayed)\n"
        "  gridfall_runtime --resume <file.gsav> [--log demo.cmdlog]  load and finish the run\n"
        "  gridfall_runtime --audiotest [--dump content/golden/acoustics.json]\n"
        "  gridfall_runtime --inspect              ECS / navmesh / AI / mission dump\n"
        "  gridfall_runtime --bench [ticks]        simulation throughput\n"
        "  gridfall_runtime --inputtest [--dump content/golden/input_routing.json]\n"
        "  gridfall_runtime --hidtest [--dump content/golden/hid_reports.json]\n"
        "  gridfall_runtime --input-probe [seconds]  open real pads/keyboards, print routed frames\n"
        "  gridfall_runtime --diag                 launch environment (use this when a run\n"
        "                                          exits immediately)\n"
        "  gridfall_runtime --game                 open the 3D game (viewer/grided_studio.html)\n"
        "  gridfall_runtime --game --trailer       the game in trailer mode (card, hard cut, drill bus)\n"
        "                                          in the default browser: PLAY LIVE mode\n"
        "  --root <dir>   content root to use instead of the auto-detected one\n"
        "  --pause        wait for Enter before exiting (double-click / .bat friendly)\n");
}

// ---------------------------------------------------------------------------
//  --diag: everything needed to explain a launch that produced no output.
// ---------------------------------------------------------------------------
int run_diag(const char* argv0) {
    const std::string cwd = current_dir();
    const std::string xdir = exe_dir(argv0);
    std::printf("[DIAG] platform        %s, %llu-bit, %s\n", platform_name(),
                static_cast<unsigned long long>(sizeof(void*) * 8u), compiler_name());
    std::printf("[DIAG] argv[0]         %s\n", argv0 ? argv0 : "(null)");
    std::printf("[DIAG] exe directory   %s\n", xdir.empty() ? "(none in argv[0])" : xdir.c_str());
    std::printf("[DIAG] working dir     %s\n", cwd.empty() ? "(unknown)" : cwd.c_str());
    std::printf("[DIAG] stdin is a tty  %s\n", stdin_is_interactive() ? "yes (interactive session available)" : "no (batch mode)");
    std::printf("[DIAG] content root    %s\n", g_root_note.c_str());
    if (g_root_note != "working directory" && g_root_note != "NOT FOUND")
        std::printf("[DIAG] (the process cd's there before any content is opened)\n");
    // Required content vs. writable output dirs: a missing build/ is normal on
    // a clean checkout (--demo creates it), a missing .cfg is fatal.
    struct Probe { const char* path; bool required; } probes[] = {
        {kCfgPath, true}, {kMissionPath, true}, {kProfilePath, true},
        {"content/data/ordnance.cfg", true}, {"content/data/ai_concepts.weights", true},
        {"content/golden/rainline.hash", true}, {"build", false}};
    int missing = 0;
    for (const Probe& pr : probes) {
        const bool ok = is_dir(pr.path) || path_exists(pr.path);
        if (!ok && pr.required) ++missing;
        std::printf("[DIAG] %-38s %s\n", pr.path,
                    ok ? "ok" : (pr.required ? "MISSING" : "absent (created by --demo)"));
    }
    std::printf("[DIAG] %d missing file(s). A missing file is the usual reason a\n"
                "       double-clicked exe exits before it can print anything.\n", missing);
    return missing == 0 ? 0 : 2;
}

// ---------------------------------------------------------------------------
//  No arguments -> an interactive session. A double-clicked exe must not exit
//  before the player can read what it printed, so the default is a menu rather
//  than a usage dump. Piped stdin (CI, .bat) gets the self-test and returns.
// ---------------------------------------------------------------------------
constexpr uint32_t kDemoTicks = 1400;

int session_demo() {
    return run_demo("build/trace_rainline.json", "build/demo.cmdlog", kDemoTicks);
}

int run_session() {
    std::printf("\n[GRIDFALL] content root: %s\n",
                current_dir().empty() ? "?" : current_dir().c_str());
    std::printf("[GRIDFALL] boot self-test\n\n");
    const int boot = run_selftest();

    for (;;) {
        std::printf("\n=============================================================\n");
        std::printf(" 1  boot self-test            (fast assertions on the tick clock)\n");
        std::printf(" 2  run the Rainline demo     -> build/trace_rainline.json + demo.cmdlog\n");
        std::printf(" 3  inspect state             (ECS, navmesh, AI, mission)\n");
        std::printf(" 4  bench                     (simulation throughput)\n");
        std::printf(" 5  input report              (17 device profiles + resolver probes)\n");
        std::printf(" 6  controls lab              (what to open, and where it lives)\n");
        std::printf(" 7  diagnostics               (paths, platform, missing files)\n");
        std::printf(" 8  LAUNCH 3D GAME             (opens viewer/grided_studio.html - PLAY LIVE)\n");
        std::printf(" q  quit\n");
        std::printf("=============================================================\n> ");
        std::fflush(stdout);

        char line[64] = {};
        if (!std::fgets(line, sizeof line, stdin)) { std::printf("\n"); return boot; }
        const char c = line[0];
        if (c == 'q' || c == 'Q' || c == '\n') return boot;
        if (c == '1') { run_selftest(); continue; }
        if (c == '2') { session_demo(); continue; }
        if (c == '3') { run_inspect(); continue; }
        if (c == '4') { run_bench(600); continue; }
        if (c == '5') { run_inputtest(nullptr); continue; }
        if (c == '6') {
            std::printf("\n[controls] viewer/controls_lab.html - self-contained, no network.\n"
                        "           Regenerate after any profile/fixture change:\n"
                        "             python3 scripts/pack_viewer.py --controls\n"
                        "           Verify headlessly:\n"
                        "             node tools/ci/check_controls.js viewer/controls_lab.html\n"
                        "           Design + limits: docs/CONTROLS.md\n");
            continue;
        }
        if (c == '7') { run_diag("(session)"); continue; }
        if (c == '8') { launch_game(true); continue; }
        std::printf("[session] unknown choice '%c'\n", c);
    }
}

} // namespace

// ---------------------------------------------------------------------------
//  mode dispatch (after the launch environment is settled)
// ---------------------------------------------------------------------------
namespace {
int dispatch(int argc, char** argv) {
    const std::string mode = argv[1];
    if (mode == "--selftest") return run_selftest();
    if (mode == "--inspect")  return run_inspect();
    if (mode == "--diag")     return run_diag(argv[0]);
    if (mode == "--game")     return launch_game(true, argc >= 3 && !std::strcmp(argv[2], "--trailer"));
    if (mode == "--inputtest") return run_inputtest(argc >= 4 && !std::strcmp(argv[2], "--dump") ? argv[3] : nullptr);
    if (mode == "--hidtest") return run_hidtest(argc >= 4 && !std::strcmp(argv[2], "--dump") ? argv[3] : nullptr);
    if (mode == "--audiotest") return run_audiotest(argc >= 4 && !std::strcmp(argv[2], "--dump") ? argv[3] : nullptr);
    if (mode == "--input-probe") return run_input_probe(argc >= 3 ? std::atof(argv[2]) : 10.0);
    if (mode == "--resume") {
        if (argc < 3) { usage(); return 1; }
        const char* logp = "build/demo.cmdlog";
        for (int i = 3; i < argc; ++i)
            if (!std::strcmp(argv[i], "--log") && i + 1 < argc) logp = argv[++i];
        return run_resume(argv[2], logp);
    }
    if (mode == "--replay") {
        if (argc < 3) { usage(); return 1; }
        return run_replay(argv[2]);
    }
    if (mode == "--bench") {
        const uint64_t ticks = argc >= 3 ? std::strtoull(argv[2], nullptr, 10) : 600;
        return run_bench(ticks);
    }
    if (mode == "--demo") {
        const char* trace = "build/trace_rainline.json";
        const char* logp  = "build/demo.cmdlog";
        const char* savep = "build/demo.gsav";
        uint64_t max_ticks = 1400;
        int64_t save_at = -1;
        std::vector<ConsoleRecord> script;
        for (int i = 2; i < argc; ++i) {
            if (!std::strcmp(argv[i], "--trace") && i + 1 < argc) trace = argv[++i];
            else if (!std::strcmp(argv[i], "--log") && i + 1 < argc) logp = argv[++i];
            else if (!std::strcmp(argv[i], "--ticks") && i + 1 < argc) max_ticks = std::strtoull(argv[++i], nullptr, 10);
            else if (!std::strcmp(argv[i], "--save-at") && i + 1 < argc) save_at = std::strtoll(argv[++i], nullptr, 10);
            else if (!std::strcmp(argv[i], "--save") && i + 1 < argc) savep = argv[++i];
            else if (!std::strcmp(argv[i], "--console") && i + 1 < argc) {
                // "T:line" - a dev console line typed before tick T
                const char* spec = argv[++i];
                char* colon = nullptr;
                const unsigned long long at = std::strtoull(spec, &colon, 10);
                if (!colon || *colon != ':') { std::fprintf(stderr, "--console expects T:command\n"); return 1; }
                script.push_back({at, std::string(colon + 1)});
            }
        }
        std::stable_sort(script.begin(), script.end(),
                         [](const ConsoleRecord& a, const ConsoleRecord& b) { return a.tick < b.tick; });
        return run_demo(trace, logp, max_ticks, save_at, savep, script);
    }
    usage();
    return 1;
}
}

int main(int argc, char** argv) {
    // strtod() parses every float in content/data/*.cfg, and strtod is
    // locale-sensitive: on a comma-decimal machine "1.5" would parse as 1.0.
    // Pin the numeric locale before any config is read, on every platform.
    std::setlocale(LC_NUMERIC, "C");
    launch_log_open(argv[0] ? argv[0] : "");
    const std::string started_in = current_dir();

    // ---- global flags, stripped before mode dispatch ----------------------
    bool want_pause = false;
    std::string root_override;
    int keep = 1;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--pause")) { want_pause = true; continue; }
        if (!std::strcmp(argv[i], "--root") && i + 1 < argc) { root_override = argv[++i]; continue; }
        argv[keep++] = argv[i];
    }
    argv[keep] = nullptr;
    argc = keep;

    // ---- locate content/, then make every relative path mean the same thing
    const std::string root = find_content_root(argv[0], root_override);
    if (!root_override.empty() && !root.empty()) g_root_note = "--root " + root;
    else if (!root.empty())                     g_root_note = "walked up from the executable to " + root;
    else if (path_exists(kCfgPath))             g_root_note = "working directory";
    if (!root.empty()) set_cwd(root);
    const bool have_content = path_exists(kCfgPath);
    launch_log("start cwd=%s root=%s platform=%s mode=%s tty=%d content=%s",
               started_in.empty() ? "?" : started_in.c_str(),
               current_dir().empty() ? "?" : current_dir().c_str(), platform_name(),
               argc >= 2 ? argv[1] : "(session)", stdin_is_interactive() ? 1 : 0,
               have_content ? "found" : "MISSING");

    std::printf("[GRIDFALL] 2 LIE IN THE DARK: OPERATION ZERO HOUR - Scorpion Venom Engine beta\n");
    if (!have_content) {
        std::fprintf(stderr,
                     "[launch] WARNING: %s not found from %s.\n"
                     "[launch] Content is loaded relative to the working directory; run the exe\n"
                     "[launch] from the project root, or pass --root <project dir>, or run --diag.\n",
                     kCfgPath, current_dir().empty() ? "?" : current_dir().c_str());
    }

    int code;
    if (argc < 2) {
        // A double-clicked exe used to print usage and vanish. Interactive
        // terminals get a session that waits for input; pipes get the
        // self-test and exit, so .bat/CI usage keeps working.
        code = stdin_is_interactive() ? run_session() : run_selftest();
    } else {
        code = dispatch(argc, argv);
    }
    launch_log("exit=%d", code);
    std::fflush(stdout);

    // --pause is the .bat/double-click guarantee that the last lines are
    // readable; it is a no-op when stdin is not a terminal (never hangs CI).
    if (want_pause && stdin_is_interactive()) wait_for_enter("\nPress Enter to exit...");
    if (g_launch_log) std::fclose(g_launch_log);
    return code;
}
