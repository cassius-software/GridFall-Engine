// ===========================================================================
//  platform/native_main.cpp - Standalone Native Desktop App (SDL3 + Vulkan)
//
//  Controls:
//    WASD / Left Stick      move (camera-relative on foot, throttle/steer in car)
//    Mouse / Right Stick    look (Esc unlocks cursor, click window to recapture)
//    LMB / L2               fire left hand
//    RMB / R2               fire right hand
//    Shift / L3             sprint
//    C or Ctrl / Circle     crouch (also Edge right paddle 1)
//    V / R3 or L1           inject Scorpion Venom (also Edge left paddle 1)
//    Q / Triangle           swap hands (also Edge left paddle 2)
//    E / Create             mount or dismount vehicle (also Edge right paddle 2)
//    F / Options or Square  interact
//    1 / 2                  cycle left / right weapon (sandbox quick-switch)
//    F1..F6                 load missions m0..m5
//    F9 (or R when dead)    restart current mission
// ===========================================================================

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#else
#include <unistd.h>
#endif

#include "../core/config.hpp"
#include "../core/detmath.hpp"
#include "../core/nextgen_gameplay_modes.hpp"
#include "../input/devices.hpp"
#include "../input/dualsense_edge_hid.hpp"
#include "../physics/ballistics.hpp"
#include "../render/fp_viewmodel_rig.hpp"
#include "../render/vk/vk_native_renderer.hpp"
#include "../sim/command_frame.hpp"
#include "../sim/simulation.hpp"
#include "../sim/vehicles.hpp"

namespace {

struct MissionEntry {
    const char* label;
    const char* path;
    float       spawn_yaw;
};

constexpr MissionEntry kMissions[] = {
    {"M0 Recess Rush",        "content/missions/bin/m0_recess_rush.gmb",          1.5707963f},
    {"M1 Rainline",           "content/missions/bin/m1_rainline_infiltration.gmb", 1.5707963f},
    {"M2 Collapsing Alley",   "content/missions/bin/m2_alley_trap_phoenix.gmb",   0.75f},
    {"M3 Derelict Warehouse", "content/missions/bin/m3_derelict_warehouse.gmb",   0.0f},
    {"M4 Industrial Crucible","content/missions/bin/m4_industrial_crucible.gmb",  0.0f},
    {"M5 Zero Hour Sanctum",  "content/missions/bin/m5_zero_hour_sanctum.gmb",    0.0f},
};
constexpr size_t kMissionCount = sizeof(kMissions) / sizeof(kMissions[0]);

constexpr gridfall::ballistics::WeaponId kLeftCycle[] = {
    gridfall::ballistics::WeaponId::Suppressed9mm,
    gridfall::ballistics::WeaponId::Carbine800,
    gridfall::ballistics::WeaponId::CqcBlade,
};
constexpr gridfall::ballistics::WeaponId kRightCycle[] = {
    gridfall::ballistics::WeaponId::Breacher12ga,
    gridfall::ballistics::WeaponId::Carbine800,
    gridfall::ballistics::WeaponId::Grenade40mm,
    gridfall::ballistics::WeaponId::StructuralCharge,
    gridfall::ballistics::WeaponId::CqcBlade,
};

template <size_t N>
gridfall::ballistics::WeaponId cycle_weapon(gridfall::ballistics::WeaponId cur,
                                            const gridfall::ballistics::WeaponId (&list)[N]) {
    for (size_t i = 0; i < N; ++i) {
        if (list[i] == cur) return list[(i + 1) % N];
    }
    return list[0];
}

std::string base_dir_from_sdl() {
    const char* p = SDL_GetBasePath();
    return p ? std::string(p) : std::string("./");
}

bool file_exists(const std::string& p) {
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) return false;
    std::fclose(f);
    return true;
}

std::string find_content_root(const std::string& exe_dir) {
    if (file_exists("content/data/gameplay.cfg")) return "./";
    std::string dir = exe_dir;
    for (int up = 0; up < 6; ++up) {
        if (file_exists(dir + "content/data/gameplay.cfg")) return dir;
        while (!dir.empty() && (dir.back() == '/' || dir.back() == '\\')) dir.pop_back();
        const size_t pos = dir.find_last_of("/\\");
        if (pos == std::string::npos || (pos == 2 && dir.size() >= 2 && dir[1] == ':')) break;
        dir = dir.substr(0, pos + 1);
    }
    return "./";
}

void change_dir(const std::string& dir) {
    if (dir.empty() || dir == "./") return;
#if defined(_WIN32)
    (void)_chdir(dir.c_str());
#else
    (void)chdir(dir.c_str());
#endif
}

float norm_axis(Sint16 v) noexcept {
    return (v < 0) ? (static_cast<float>(v) / 32768.0f) : (static_cast<float>(v) / 32767.0f);
}

void radial_stick(float x, float y, float dead, float& ox, float& oy) noexcept {
    const float m = std::sqrt(x * x + y * y);
    if (m <= dead) { ox = 0.0f; oy = 0.0f; return; }
    const float t = std::min(1.0f, (m - dead) / std::max(1e-4f, 1.0f - dead));
    const float s = (t * t) / m; // quadratic curve for crisp precision near center
    ox = x * s;
    oy = y * s;
}

bool is_dualsense(uint16_t vid, uint16_t pid, SDL_GamepadType t) noexcept {
    if (vid == gridfall::input::SONY_VID &&
        (pid == gridfall::input::DUALSENSE_PID || pid == gridfall::input::DUALSENSE_EDGE_PID)) {
        return true;
    }
    return t == SDL_GAMEPAD_TYPE_PS5;
}

struct DualSenseOutCache {
    std::array<uint8_t, 47> last{};
    bool     has_last = false;
    bool     warned_fail = false;
    uint32_t since_send = 0;

    void reset() noexcept { has_last = false; since_send = 0; }

    void send(SDL_Gamepad* pad, bool supported,
              const gridfall::sim::Simulation& sim,
              uint8_t bass, uint8_t snap) noexcept {
        if (!pad || !supported) return;
        gridfall::input::ControllerState st{};
        st.player_index = 0;
        st.venom_active = sim.venom_active();
        gridfall::math::Vec3 rpos{};
        st.radio_window_active = sim.alarm() || sim.active_radio_call(rpos);
        st.heat_tier = sim.heat_tier();
        st.tick = static_cast<uint32_t>(sim.tick_count());

        uint8_t usb[gridfall::input::kUsbReportSize]{};
        gridfall::input::build_usb_report(usb, sim.left_weapon(), sim.right_weapon(),
                                          gridfall::input::HapticMix{bass, snap}, st);
        // SDL3 SDL_SendGamepadEffect takes DS5EffectsState_t: 47 bytes WITHOUT usb[0] (0x02).
        const uint8_t* payload = &usb[1];
        ++since_send;
        if (has_last && std::memcmp(last.data(), payload, 47) == 0 && since_send < 30) return;

        if (SDL_SendGamepadEffect(pad, payload, 47)) {
            std::memcpy(last.data(), payload, 47);
            has_last = true;
            since_send = 0;
        } else if (!warned_fail) {
            warned_fail = true;
            std::fprintf(stdout, "[INPUT] DualSense effect note: %s\n", SDL_GetError());
            std::fflush(stdout);
        }
    }
};

void log_device_diag(SDL_JoystickID id, bool is_gamepad, const char* status) {
    const uint16_t vid = SDL_GetJoystickVendorForID(id);
    const uint16_t pid = SDL_GetJoystickProductForID(id);
    const char* nm = SDL_GetJoystickNameForID(id);
    std::fprintf(stdout, "[INPUT] %04X:%04X %s | gamepad=%s | %s\n",
                 vid, pid, nm ? nm : "(unnamed)", is_gamepad ? "yes" : "no", status ? status : "ok");
    if (!is_gamepad && vid == gridfall::input::SONY_VID) {
        std::fprintf(stdout, "[INPUT] HINT: close Steam Input or DS4Windows if DualSense is locked.\n");
    }
    std::fflush(stdout);
}

} // namespace

int main(int argc, char** argv) {
    std::setlocale(LC_NUMERIC, "C");

    bool smoke_mode = false;
    size_t mission_idx = 1; // default: M1 Rainline Infiltration
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--smoke") == 0) smoke_mode = true;
        else if (std::strcmp(argv[i], "--mission") == 0 && i + 1 < argc) {
            const int v = std::atoi(argv[++i]);
            if (v >= 0 && v < static_cast<int>(kMissionCount)) mission_idx = static_cast<size_t>(v);
        }
    }

    // MUST be set before SDL_Init so HIDAPI exposes DualSense / Edge over USB & BT.
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_PS5_PLAYER_LED, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ENHANCED_REPORTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");

    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK)) {
        std::fprintf(stderr, "[native] SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }

    const std::string exe_dir = base_dir_from_sdl();
    const std::string root = find_content_root(exe_dir);
    change_dir(root);
    std::fprintf(stdout, "[native] Content root: %s\n", root.c_str());

    gridfall::core::Config cfg;
    if (!cfg.load("content/data/gameplay.cfg")) {
        std::fprintf(stderr, "[native] Failed to load content/data/gameplay.cfg (root=%s)\n", root.c_str());
        SDL_Quit();
        return 2;
    }

    auto sim = std::make_unique<gridfall::sim::Simulation>();
    auto load_mission = [&](size_t idx) -> bool {
        auto fresh = std::make_unique<gridfall::sim::Simulation>();
        if (!fresh->init(cfg, kMissions[idx].path)) {
            std::fprintf(stderr, "[native] Failed to load mission %s\n", kMissions[idx].path);
            return false;
        }
        fresh->set_trace_enabled(false); // prevent unbounded TraceSample memory growth
        sim = std::move(fresh);
        mission_idx = idx;
        std::fprintf(stdout, "[native] Loaded %s (%u boxes, %u agents, %u vehicles)\n",
                     kMissions[idx].label, sim->geometry().count(),
                     sim->agent_count(), sim->vehicles().count);
        std::fflush(stdout);
        return true;
    };
    if (!load_mission(mission_idx)) {
        SDL_Quit();
        return 3;
    }

    int win_w = 1280, win_h = 720;
    SDL_Window* window = SDL_CreateWindow(
        "2 Lie in the Dark: Director's Cut",
        win_w, win_h,
        SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window) {
        std::fprintf(stderr, "[native] SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 4;
    }

    Uint32 ext_count = 0;
    const char* const* sdl_exts = SDL_Vulkan_GetInstanceExtensions(&ext_count);
    std::vector<const char*> exts(sdl_exts, sdl_exts + ext_count);

    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "2 Lie in the Dark: Director's Cut";
    app.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app.pEngineName = "GRIDFALL / Scorpion Venom Engine";
    app.engineVersion = VK_MAKE_VERSION(0, 1, 0);
    app.apiVersion = VK_API_VERSION_1_3;

    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ici.ppEnabledExtensionNames = exts.data();
#ifndef NDEBUG
    const char* val_layer = "VK_LAYER_KHRONOS_validation";
    uint32_t avail_layers = 0;
    vkEnumerateInstanceLayerProperties(&avail_layers, nullptr);
    std::vector<VkLayerProperties> lp(avail_layers);
    if (avail_layers > 0) vkEnumerateInstanceLayerProperties(&avail_layers, lp.data());
    for (const auto& l : lp) {
        if (std::strcmp(l.layerName, val_layer) == 0) {
            ici.enabledLayerCount = 1;
            ici.ppEnabledLayerNames = &val_layer;
            break;
        }
    }
#endif
    VkInstance instance = VK_NULL_HANDLE;
    if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) {
        std::fprintf(stderr, "[native] vkCreateInstance failed\n");
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 5;
    }

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(window, instance, nullptr, &surface)) {
        std::fprintf(stderr, "[native] SDL_Vulkan_CreateSurface failed: %s\n", SDL_GetError());
        vkDestroyInstance(instance, nullptr);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 6;
    }

    SDL_GetWindowSizeInPixels(window, &win_w, &win_h);
    gridfall::vk_native::VkNativeRenderer renderer;
    auto pick_spv = [&](const char* fname) -> std::string {
        const std::string a = exe_dir + fname;
        if (file_exists(a)) return a;
        const std::string b = exe_dir + "shaders/" + fname;
        if (file_exists(b)) return b;
        return std::string("shaders/") + fname;
    };
    if (!renderer.init(instance, surface, static_cast<uint32_t>(std::max(1, win_w)),
                       static_cast<uint32_t>(std::max(1, win_h)),
                       pick_spv("gridfall_native.vert.spv"), pick_spv("gridfall_native.frag.spv"))) {
        std::fprintf(stderr, "[native] VkNativeRenderer init failed\n");
        vkDestroySurfaceKHR(instance, surface, nullptr);
        vkDestroyInstance(instance, nullptr);
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 7;
    }

    // Controller attachment (gamepad preferred, raw joystick fallback actually polled)
    SDL_Gamepad*  active_pad = nullptr;
    SDL_Joystick* fallback_joy = nullptr;
    bool          pad_is_dualsense = false;
    std::string   active_pad_name = "KB+M";
    DualSenseOutCache ds_out{};

    auto clear_pad = [&]() {
        if (active_pad) { SDL_CloseGamepad(active_pad); active_pad = nullptr; }
        if (fallback_joy) { SDL_CloseJoystick(fallback_joy); fallback_joy = nullptr; }
        pad_is_dualsense = false;
        active_pad_name = "KB+M";
        ds_out.reset();
    };

    auto try_claim_id = [&](SDL_JoystickID id) {
        if (active_pad || fallback_joy) return;
        const bool is_gp = SDL_IsGamepad(id);
        if (is_gp) {
            active_pad = SDL_OpenGamepad(id);
            if (active_pad) {
                const uint16_t vid = SDL_GetGamepadVendor(active_pad);
                const uint16_t pid = SDL_GetGamepadProduct(active_pad);
                pad_is_dualsense = is_dualsense(vid, pid, SDL_GetGamepadType(active_pad));
                const char* nm = SDL_GetGamepadName(active_pad);
                active_pad_name = (pid == gridfall::input::DUALSENSE_EDGE_PID)
                    ? "DualSense Edge" : (pad_is_dualsense ? "DualSense" : (nm ? nm : "Gamepad"));
                log_device_diag(id, true, "opened");
                return;
            }
            log_device_diag(id, true, SDL_GetError());
        }
        fallback_joy = SDL_OpenJoystick(id);
        if (fallback_joy) {
            const char* nm = SDL_GetJoystickName(fallback_joy);
            active_pad_name = nm ? nm : "Joystick";
            log_device_diag(id, false, "opened_raw_joystick");
        } else {
            log_device_diag(id, is_gp, SDL_GetError());
        }
    };

    int gp_count = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&gp_count)) {
        for (int i = 0; i < gp_count; ++i) try_claim_id(ids[i]);
        SDL_free(ids);
    }
    if (!active_pad && !fallback_joy) {
        int joy_count = 0;
        if (SDL_JoystickID* jids = SDL_GetJoysticks(&joy_count)) {
            for (int i = 0; i < joy_count; ++i) try_claim_id(jids[i]);
            SDL_free(jids);
        }
    }

    bool mouse_captured = !smoke_mode;
    bool skip_next_mouse = true;
    bool minimized = false;
    bool has_focus = true;
    if (mouse_captured) SDL_SetWindowRelativeMouseMode(window, true);

    float yaw = kMissions[mission_idx].spawn_yaw;
    float pitch = 0.0f;
    bool running = true;

    gridfall::modes::VenomOverdriveState venom_state{};
    gridfall::viewmodel::FpViewmodelRig vm_left_rig{};
    gridfall::viewmodel::FpViewmodelRig vm_right_rig{};
    float flash_l = 0.0f, flash_r = 0.0f;
    float damage_flash = 0.0f;
    float haptic_snap = 0.0f, haptic_bass = 0.0f;
    float prev_hp = sim->player_health();
    int32_t prev_cd_l = 0, prev_cd_r = 0;

    // Edge-triggered latches (preserved across 0-tick render frames, consumed once per sim tick)
    bool latch_swap = false, latch_mount = false, latch_interact = false, latch_venom = false;
    bool latch_fire_l = false, latch_fire_r = false;
    bool prev_gp_swap = false, prev_gp_mount = false, prev_gp_interact = false, prev_gp_venom = false;

    constexpr double kFixedDt = 1.0 / 60.0;
    double accumulator = 0.0;
    double elapsed_s = 0.0;
    double title_timer = 0.0;
    uint32_t fps_frames = 0;
    uint32_t total_frames = 0;
    Uint64 prev_ns = SDL_GetTicksNS();

    auto reset_view_state = [&]() {
        yaw = kMissions[mission_idx].spawn_yaw;
        pitch = 0.0f;
        venom_state = {};
        vm_left_rig = {};
        vm_right_rig = {};
        flash_l = flash_r = damage_flash = haptic_snap = haptic_bass = 0.0f;
        prev_hp = sim->player_health();
        prev_cd_l = prev_cd_r = 0;
        latch_swap = latch_mount = latch_interact = latch_venom = latch_fire_l = latch_fire_r = false;
        accumulator = 0.0;
    };

    auto set_capture = [&](bool on) {
        mouse_captured = on;
        skip_next_mouse = true;
        SDL_SetWindowRelativeMouseMode(window, on);
    };

    std::fprintf(stdout,
        "[native] Ready. WASD move | Mouse look | LMB/RMB fire L/R | Shift sprint | C crouch | "
        "V venom | Q swap | E vehicle | F interact | 1/2 cycle weapons | F1-F6 missions | F9 restart | Esc cursor\n");
    std::fflush(stdout);

    while (running) {
        const Uint64 now_ns = SDL_GetTicksNS();
        double dt = std::clamp(static_cast<double>(now_ns - prev_ns) * 1e-9, 0.0, 0.1);
        prev_ns = now_ns;

        SDL_Event ev{};
        while (SDL_PollEvent(&ev)) {
            if (ev.type == SDL_EVENT_QUIT) {
                running = false;
            } else if (ev.type == SDL_EVENT_WINDOW_MINIMIZED) {
                minimized = true;
                set_capture(false);
            } else if (ev.type == SDL_EVENT_WINDOW_RESTORED) {
                minimized = false;
                SDL_GetWindowSizeInPixels(window, &win_w, &win_h);
                if (win_w > 0 && win_h > 0) renderer.resize(static_cast<uint32_t>(win_w), static_cast<uint32_t>(win_h));
            } else if (ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
                win_w = ev.window.data1;
                win_h = ev.window.data2;
                minimized = (win_w <= 0 || win_h <= 0);
                if (!minimized) renderer.resize(static_cast<uint32_t>(win_w), static_cast<uint32_t>(win_h));
            } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
                has_focus = false;
                set_capture(false);
                latch_swap = latch_mount = latch_interact = latch_venom = latch_fire_l = latch_fire_r = false;
            } else if (ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
                has_focus = true;
                skip_next_mouse = true;
            } else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN && has_focus) {
                if (!mouse_captured && ev.button.button == SDL_BUTTON_LEFT) {
                    set_capture(true); // click to recapture (swallow shot)
                } else if (mouse_captured) {
                    if (ev.button.button == SDL_BUTTON_LEFT)  latch_fire_l = true;
                    if (ev.button.button == SDL_BUTTON_RIGHT) latch_fire_r = true;
                }
            } else if (ev.type == SDL_EVENT_KEY_DOWN && !ev.key.repeat) {
                const SDL_Keycode k = ev.key.key;
                if (k == SDLK_ESCAPE) {
                    set_capture(!mouse_captured);
                } else if (k == SDLK_Q) {
                    latch_swap = true;
                } else if (k == SDLK_E) {
                    latch_mount = true;
                } else if (k == SDLK_F) {
                    latch_interact = true;
                } else if (k == SDLK_V) {
                    latch_venom = true;
                } else if (k == SDLK_1) {
                    sim->set_weapons(cycle_weapon(sim->left_weapon(), kLeftCycle), sim->right_weapon());
                } else if (k == SDLK_2) {
                    sim->set_weapons(sim->left_weapon(), cycle_weapon(sim->right_weapon(), kRightCycle));
                } else if (k == SDLK_F9 || (k == SDLK_R && sim->player_health() <= 0.0f)) {
                    if (load_mission(mission_idx)) reset_view_state();
                } else if (k >= SDLK_F1 && k <= SDLK_F6) {
                    const size_t target = static_cast<size_t>(k - SDLK_F1);
                    if (target < kMissionCount && load_mission(target)) reset_view_state();
                }
            } else if (ev.type == SDL_EVENT_MOUSE_MOTION && mouse_captured && has_focus) {
                if (skip_next_mouse) {
                    skip_next_mouse = false;
                } else {
                    const float dx = std::clamp(ev.motion.xrel, -400.0f, 400.0f);
                    const float dy = std::clamp(ev.motion.yrel, -400.0f, 400.0f);
                    yaw = gridfall::detmath::wrap_pi(yaw - dx * 0.0022f);
                    pitch = std::clamp(pitch - dy * 0.0022f, -1.50f, 1.50f);
                }
            } else if (ev.type == SDL_EVENT_GAMEPAD_ADDED) {
                try_claim_id(ev.gdevice.which);
            } else if (ev.type == SDL_EVENT_JOYSTICK_ADDED) {
                try_claim_id(ev.jdevice.which);
            } else if (ev.type == SDL_EVENT_GAMEPAD_REMOVED && active_pad &&
                       SDL_GetGamepadID(active_pad) == ev.gdevice.which) {
                std::fprintf(stdout, "[INPUT] Gamepad disconnected.\n");
                clear_pad();
            } else if (ev.type == SDL_EVENT_JOYSTICK_REMOVED && fallback_joy &&
                       SDL_GetJoystickID(fallback_joy) == ev.jdevice.which) {
                std::fprintf(stdout, "[INPUT] Joystick disconnected.\n");
                clear_pad();
            }
        }

        if (minimized) {
            SDL_Delay(16);
            continue;
        }

        const bool paused = !smoke_mode && (!mouse_captured && !active_pad && !fallback_joy);
        float move_x = 0.0f, move_z = 0.0f;
        bool fire_l = false, fire_r = false, sprint = false, crouch = false;

        if (has_focus && !smoke_mode) {
            if (mouse_captured) {
                const bool* keys = SDL_GetKeyboardState(nullptr);
                move_x = (keys[SDL_SCANCODE_D] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_A] ? 1.0f : 0.0f);
                move_z = (keys[SDL_SCANCODE_W] ? 1.0f : 0.0f) - (keys[SDL_SCANCODE_S] ? 1.0f : 0.0f);
                sprint = keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT];
                crouch = keys[SDL_SCANCODE_C] || keys[SDL_SCANCODE_LCTRL];
                const SDL_MouseButtonFlags mbtn = SDL_GetMouseState(nullptr, nullptr);
                fire_l = (mbtn & SDL_BUTTON_LMASK) != 0;
                fire_r = (mbtn & SDL_BUTTON_RMASK) != 0;
            }

            if (active_pad) {
                float lx = 0.0f, ly = 0.0f, rx = 0.0f, ry = 0.0f;
                radial_stick(norm_axis(SDL_GetGamepadAxis(active_pad, SDL_GAMEPAD_AXIS_LEFTX)),
                             -norm_axis(SDL_GetGamepadAxis(active_pad, SDL_GAMEPAD_AXIS_LEFTY)),
                             0.15f, lx, ly);
                radial_stick(norm_axis(SDL_GetGamepadAxis(active_pad, SDL_GAMEPAD_AXIS_RIGHTX)),
                             -norm_axis(SDL_GetGamepadAxis(active_pad, SDL_GAMEPAD_AXIS_RIGHTY)),
                             0.15f, rx, ry);
                if (lx != 0.0f || ly != 0.0f) { move_x = lx; move_z = ly; }
                yaw = gridfall::detmath::wrap_pi(yaw - rx * 2.9f * static_cast<float>(dt));
                pitch = std::clamp(pitch + ry * 2.3f * static_cast<float>(dt), -1.50f, 1.50f);

                if (norm_axis(SDL_GetGamepadAxis(active_pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER))  > 0.30f) fire_l = true;
                if (norm_axis(SDL_GetGamepadAxis(active_pad, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)) > 0.30f) fire_r = true;
                if (SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_LEFT_STICK)) sprint = true;
                if (SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_EAST) ||
                    SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE1)) crouch = true;

                const bool gp_swap = SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_NORTH) ||
                                     SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_LEFT_PADDLE2);
                const bool gp_mount = SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_BACK) ||
                                      SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_RIGHT_PADDLE2);
                const bool gp_interact = SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_WEST) ||
                                         SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_START);
                const bool gp_venom = SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_RIGHT_STICK) ||
                                      SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) ||
                                      SDL_GetGamepadButton(active_pad, SDL_GAMEPAD_BUTTON_LEFT_PADDLE1);
                if (gp_swap && !prev_gp_swap)         latch_swap = true;
                if (gp_mount && !prev_gp_mount)       latch_mount = true;
                if (gp_interact && !prev_gp_interact) latch_interact = true;
                if (gp_venom && !prev_gp_venom)       latch_venom = true;
                prev_gp_swap = gp_swap; prev_gp_mount = gp_mount;
                prev_gp_interact = gp_interact; prev_gp_venom = gp_venom;
            } else if (fallback_joy) {
                const int nax = SDL_GetNumJoystickAxes(fallback_joy);
                const int nbt = SDL_GetNumJoystickButtons(fallback_joy);
                if (nax >= 2) {
                    float lx = 0.0f, ly = 0.0f;
                    radial_stick(norm_axis(SDL_GetJoystickAxis(fallback_joy, 0)),
                                 -norm_axis(SDL_GetJoystickAxis(fallback_joy, 1)), 0.16f, lx, ly);
                    if (lx != 0.0f || ly != 0.0f) { move_x = lx; move_z = ly; }
                }
                if (nax >= 4) {
                    float rx = 0.0f, ry = 0.0f;
                    radial_stick(norm_axis(SDL_GetJoystickAxis(fallback_joy, 2)),
                                 -norm_axis(SDL_GetJoystickAxis(fallback_joy, 3)), 0.16f, rx, ry);
                    yaw = gridfall::detmath::wrap_pi(yaw - rx * 2.9f * static_cast<float>(dt));
                    pitch = std::clamp(pitch + ry * 2.3f * static_cast<float>(dt), -1.50f, 1.50f);
                }
                if (nax >= 6) {
                    if ((norm_axis(SDL_GetJoystickAxis(fallback_joy, 4)) + 1.0f) * 0.5f > 0.35f) fire_l = true;
                    if ((norm_axis(SDL_GetJoystickAxis(fallback_joy, 5)) + 1.0f) * 0.5f > 0.35f) fire_r = true;
                }
                if (nbt > 0) {
                    if (SDL_GetJoystickButton(fallback_joy, 1)) crouch = true;
                    if (nbt > 10 && SDL_GetJoystickButton(fallback_joy, 10)) sprint = true;
                    const bool jb_swap = (nbt > 3) && SDL_GetJoystickButton(fallback_joy, 3);
                    const bool jb_mount = (nbt > 8) && SDL_GetJoystickButton(fallback_joy, 8);
                    const bool jb_int = (nbt > 0) && SDL_GetJoystickButton(fallback_joy, 0);
                    const bool jb_ven = (nbt > 4) && SDL_GetJoystickButton(fallback_joy, 4);
                    if (jb_swap && !prev_gp_swap)   latch_swap = true;
                    if (jb_mount && !prev_gp_mount) latch_mount = true;
                    if (jb_int && !prev_gp_interact)latch_interact = true;
                    if (jb_ven && !prev_gp_venom)   latch_venom = true;
                    prev_gp_swap = jb_swap; prev_gp_mount = jb_mount;
                    prev_gp_interact = jb_int; prev_gp_venom = jb_ven;
                }
            }
        }

        const float mag = std::sqrt(move_x * move_x + move_z * move_z);
        if (mag > 1.0f) { move_x /= mag; move_z /= mag; }

        bool fired_l_this_frame = false;
        bool fired_r_this_frame = false;

        if (!paused) {
            accumulator += dt;
            elapsed_s += dt;
            while (accumulator >= kFixedDt) {
                gridfall::sim::CommandFrame f{};
                if (sim->mounted_vehicle() != gridfall::vehicles::kNoVehicle) {
                    f.move_z = move_z;  // throttle
                    f.move_x = -move_x; // +steer turns left in VehiclePool::update
                } else {
                    // Rotate camera-relative (right, forward) into world-space (x, z)
                    float sy = 0.0f, cy = 1.0f;
                    gridfall::detmath::sincos(yaw, sy, cy);
                    f.move_x = sy * move_z - cy * move_x;
                    f.move_z = cy * move_z + sy * move_x;
                }
                f.aim_yaw   = yaw;
                f.aim_pitch = pitch;
                f.fire_left = (fire_l || latch_fire_l) ? 1u : 0u;
                f.fire      = (fire_r || latch_fire_r) ? 1u : 0u;
                f.sprint    = sprint ? 1u : 0u;
                f.crouch    = crouch ? 1u : 0u;
                f.venom     = latch_venom ? 1u : 0u;
                f.swap      = latch_swap ? 1u : 0u;
                f.mount     = latch_mount ? 1u : 0u;
                f.interact  = latch_interact ? 1u : 0u;

                latch_swap = latch_mount = latch_interact = latch_venom = false;
                latch_fire_l = latch_fire_r = false;

                sim->tick(f);
                accumulator -= kFixedDt;

                // Detect real shots fired (respects cooldown, death, grapple)
                if (const auto* pst = sim->world().get<gridfall::ecs::PlayerState>(sim->player_entity())) {
                    if (pst->fire_cd_left > prev_cd_l)  fired_l_this_frame = true;
                    if (pst->fire_cd_right > prev_cd_r) fired_r_this_frame = true;
                    prev_cd_l = pst->fire_cd_left;
                    prev_cd_r = pst->fire_cd_right;
                }
                const float cur_hp = sim->player_health();
                if (cur_hp < prev_hp) damage_flash = std::min(1.0f, damage_flash + 0.65f);
                prev_hp = cur_hp;
            }
        }

        if (fired_l_this_frame) { flash_l = 1.0f; haptic_snap = 210.0f; haptic_bass = std::max(haptic_bass, 90.0f); }
        if (fired_r_this_frame) { flash_r = 1.0f; haptic_snap = 240.0f; haptic_bass = std::max(haptic_bass, 170.0f); }
        const float fdt = static_cast<float>(dt);
        flash_l      = std::max(0.0f, flash_l - fdt * 20.0f);
        flash_r      = std::max(0.0f, flash_r - fdt * 20.0f);
        damage_flash = std::max(0.0f, damage_flash - fdt * 2.4f);
        haptic_snap  = std::max(0.0f, haptic_snap - fdt * 1800.0f);
        haptic_bass  = std::max(0.0f, haptic_bass - fdt * 950.0f);

        // Drive Venom FX directly from authoritative simulation state (never desyncs!)
        const auto vout = venom_state.step(sim->venom_active(),
                                           sprint ? gridfall::modes::MoveAction::Slide : gridfall::modes::MoveAction::Normal,
                                           paused ? 0.0f : fdt, 1);

        if (active_pad && pad_is_dualsense) {
            ds_out.send(active_pad, true, *sim,
                        static_cast<uint8_t>(std::clamp(haptic_bass, 0.0f, 255.0f)),
                        static_cast<uint8_t>(std::clamp(haptic_snap, 0.0f, 255.0f)));
        }

        gridfall::viewmodel::PoseInput vpi_l{};
        vpi_l.move_speed_01 = paused ? 0.0f : std::min(1.0f, mag);
        vpi_l.venom_01      = venom_state.blend;
        vpi_l.fire_pulse    = fired_l_this_frame;
        vpi_l.dt_s          = paused ? 0.0f : fdt;

        gridfall::viewmodel::PoseInput vpi_r = vpi_l;
        vpi_r.fire_pulse = fired_r_this_frame;

        const bool in_veh = sim->mounted_vehicle() != gridfall::vehicles::kNoVehicle;
        const auto ppos = sim->player_pos();
        const float eye_h = in_veh ? 1.95f : (crouch ? 1.05f : 1.62f);

        gridfall::vk_native::RenderFrameInput rfi{};
        rfi.eye[0] = ppos.x;
        rfi.eye[1] = ppos.y + eye_h;
        rfi.eye[2] = ppos.z;
        rfi.yaw_rad   = gridfall::detmath::wrap_pi(yaw + sim->recoil_yaw());
        rfi.pitch_rad = std::clamp(pitch + sim->recoil_pitch(), -1.52f, 1.52f);
        rfi.fov_deg   = 74.0f + sim->recoil_state().fov.x;
        rfi.elapsed_s = static_cast<float>(elapsed_s);
        rfi.venom_fx[0] = vout.ev100_punch;
        rfi.venom_fx[2] = vout.desaturation;
        rfi.venom_fx[3] = venom_state.blend;
        rfi.damage_flash_01 = (sim->player_health() <= 0.0f) ? 0.70f : std::max(damage_flash, sim->player_flash());
        rfi.crosshair_spread = std::min(1.0f, mag * (sprint ? 0.8f : 0.35f) + (flash_l + flash_r) * 0.6f);
        rfi.hide_viewmodels = in_veh;
        rfi.show_paused_tint = paused;
        rfi.left_hand  = {vm_left_rig.step(vpi_l),  sim->left_weapon(),  flash_l};
        rfi.right_hand = {vm_right_rig.step(vpi_r), sim->right_weapon(), flash_r};

        renderer.render_frame(*sim, rfi);

        title_timer += dt;
        ++fps_frames;
        ++total_frames;

        if (title_timer >= 0.4) {
            const double fps = static_cast<double>(fps_frames) / std::max(1e-3, title_timer);
            const char* lw = gridfall::ballistics::WeaponTable::name(sim->left_weapon());
            const char* rw = gridfall::ballistics::WeaponTable::name(sim->right_weapon());
            const char* status = (sim->player_health() <= 0.0f) ? " [DOWN - press R]"
                               : paused ? " [CURSOR FREE - click to play]" : "";
            char title[384];
            std::snprintf(title, sizeof(title),
                          "2 Lie in the Dark | %s | %.0f FPS | HP %.0f | L:%s R:%s | %s | %u/%zu obj%s",
                          kMissions[mission_idx].label, fps, sim->player_health(),
                          lw, rw, active_pad_name.c_str(),
                          sim->mission().done_count(), sim->mission().objectives().size(), status);
            SDL_SetWindowTitle(window, title);
            title_timer = 0.0;
            fps_frames = 0;
        }

        if (smoke_mode && total_frames >= 5) {
            std::fprintf(stdout, "[smoke] PASS: rendered %u frames on %s, hash=%016llx\n",
                         total_frames, renderer.gpu_name().c_str(),
                         static_cast<unsigned long long>(sim->state_hash()));
            break;
        }
    }

    clear_pad();
    renderer.shutdown();
    vkDestroySurfaceKHR(instance, surface, nullptr);
    vkDestroyInstance(instance, nullptr);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
