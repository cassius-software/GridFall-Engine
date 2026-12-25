// ===========================================================================
//  input/devices.hpp - device database + "perfect auto-config" resolver (M3)
//
//  The problem this solves: the same game has to feel native on a DualSense
//  Edge over USB, the same pad over Bluetooth (different report layout), an
//  Xbox pad on Windows, a Switch Pro on macOS, a Steam Deck's built-in controls,
//  a phone with no buttons at all, and a Vision Pro where the controller is a
//  gaze ray and a pinch. Nothing here talks to an OS: the platform layer fills a
//  DeviceDescriptor, this header decides which data-defined profile wins and
//  what each semantic button means.
//
//  Matching order mirrors SDL3's gamecontrollerdb (GUID -> VID/PID -> name
//  CRC -> name substring -> kind default), because that is the order that has
//  survived twenty years of real hardware. The database itself is our own
//  format (content/data/input_profiles.cfg) so it can carry features SDL does
//  not model: adaptive-trigger supports, spatial (6DoF) controllers, touch
//  layouts and XR hand input.
//
//  Zero OOP: plain structs, fixed arrays, free functions. No allocation after
//  load(). Everything is deterministic and unit-testable without hardware.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cstdlib>

namespace gridfall::input {

// ---------------------------------------------------------------------------
//  enums / constants
// ---------------------------------------------------------------------------
enum class DeviceKind : uint8_t {
    Unknown = 0, KeyboardMouse, GamepadStandard, DualSense, DualShock, Xbox,
    SwitchPro, SteamDeck, Spatial, Touch, XrHand, Adaptive
};

enum class Bus : uint8_t { Unknown = 0, Usb, Bluetooth, Virtual };
enum class Scheme : uint8_t { KeyMouse = 0, Gamepad, Touch, Xr };

inline constexpr uint32_t kMaxProfiles  = 64;
inline constexpr uint32_t kMaxButtons   = 32;
inline constexpr uint32_t kMaxAxes      = 8;
inline constexpr uint32_t kNameLen      = 64;
inline constexpr uint32_t kIdLen        = 32;

// semantic inputs (what the game asks for, never what the hardware calls it)
namespace sem {
enum : uint32_t {
    South = 0, East, West, North,          // face cluster
    L1, R1, L2, R2,                        // shoulders / triggers
    L3, R3,                                // stick clicks
    Back, Start, Guide,                    // centre cluster
    DUp, DDown, DLeft, DRight,             // d-pad
    TouchpadClick, Mute,                   // DualSense-specific
    Paddle1, Paddle2, Paddle3, Paddle4,    // Edge back paddles / Adaptive inputs
    Pinch, Gaze,                           // XR: pinch select, gaze ray
    Count
};
} // namespace sem

// feature bits (what the device can actually do)
namespace feat {
enum : uint16_t {
    None        = 0,
    Rumble      = 1u << 0,
    Haptics     = 1u << 1,   // voice-coil / HD rumble
    Gyro        = 1u << 2,
    Accel       = 1u << 3,
    Touchpad    = 1u << 4,
    Adaptive    = 1u << 5,   // adaptive triggers
    Lightbar    = 1u << 6,
    PlayerLeds  = 1u << 7,
    MuteButton  = 1u << 8,
    Paddles     = 1u << 9,
    Spatial6Dof = 1u << 10,  // tracked in space (PSVR2 Sense, Logitech Muse)
    HandTrack   = 1u << 11,  // eyes+hands (visionOS)
    Touchscreen = 1u << 12,
    Pointer     = 1u << 13,  // mouse / trackpad
    Keyboard    = 1u << 14,
};
} // namespace feat

// binding source kinds
enum class Src : uint8_t { None = 0, Button, AxisPlus, AxisMinus, Hat };

struct Binding {
    Src     src   = Src::None;
    uint8_t index = 0;
    uint8_t hat   = 0;     // hat value for Src::Hat (0..7)
    uint8_t pivot = 0;     // axis rest value: 127 for unsigned triggers, 0 for signed sticks
};

// ---------------------------------------------------------------------------
//  descriptor (filled by the platform layer) and profile (loaded from data)
// ---------------------------------------------------------------------------
struct DeviceDescriptor {
    uint16_t vid = 0;
    uint16_t pid = 0;
    Bus      bus = Bus::Unknown;
    char     name[kNameLen] = {};
    DeviceKind hinted_kind = DeviceKind::Unknown;   // e.g. Touch from a pointer event
    bool     standard_mapping = false;               // web Gamepad: mapping == "standard"
    bool     xr_standard_mapping = false;            // web XR: mapping == "xr-standard"
};

struct DeviceProfile {
    char     id[kIdLen] = {};
    char     name[kNameLen] = {};
    DeviceKind kind = DeviceKind::Unknown;
    Scheme   scheme = Scheme::Gamepad;
    uint16_t vid = 0;
    uint16_t pid = 0;
    uint8_t  bus_mask = 0;          // bit per Bus; 0 = any
    uint32_t name_crc = 0;          // CRC16(name) folded, SDL-style tie-breaker
    uint16_t features = feat::None;
    Binding  buttons[kMaxButtons];  // semantic -> physical
    uint8_t  axis_map[kMaxAxes] = {0, 1, 2, 3, 4, 5, 6, 7};
    float    deadzone_in  = 0.18f;
    float    deadzone_out = 0.12f;
    float    look_speed   = 2.6f;   // rad/s at full deflection
    bool     invert_y     = false;
    uint8_t  priority     = 0;      // higher wins ties
};

// ---------------------------------------------------------------------------
//  16-bit CRC, used for the name fingerprint (same idea as SDL's name CRC)
// ---------------------------------------------------------------------------
[[nodiscard]] inline uint16_t crc16(const char* s) noexcept {
    uint16_t crc = 0xFFFFu;
    for (; s && *s; ++s) {
        crc ^= static_cast<uint16_t>(static_cast<unsigned char>(*s)) << 8;
        for (int i = 0; i < 8; ++i)
            crc = static_cast<uint16_t>((crc & 0x8000u) ? (crc << 1) ^ 0x1021u : (crc << 1));
    }
    return crc;
}

[[nodiscard]] inline bool ieq(const char* a, const char* b) noexcept {
    if (!a || !b) return false;
    for (; *a && *b; ++a, ++b) {
        char ca = *a, cb = *b;
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return *a == *b;
}

[[nodiscard]] inline bool icontains(const char* hay, const char* needle) noexcept {
    if (!hay || !needle || !*needle) return false;
    for (const char* h = hay; *h; ++h) {
        const char* a = h;
        const char* b = needle;
        while (*a && *b) {
            char ca = *a, cb = *b;
            if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
            if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
            if (ca != cb) break;
            ++a; ++b;
        }
        if (!*b) return true;
    }
    return false;
}

[[nodiscard]] inline uint16_t hex16(const char* s) noexcept {
    return s ? static_cast<uint16_t>(std::strtoul(s, nullptr, 16)) : 0u;
}

[[nodiscard]] inline DeviceKind kind_from(const char* s) noexcept {
    if (ieq(s, "keyboard_mouse")) return DeviceKind::KeyboardMouse;
    if (ieq(s, "gamepad"))        return DeviceKind::GamepadStandard;
    if (ieq(s, "dualsense"))      return DeviceKind::DualSense;
    if (ieq(s, "dualshock"))      return DeviceKind::DualShock;
    if (ieq(s, "xbox"))           return DeviceKind::Xbox;
    if (ieq(s, "switch"))         return DeviceKind::SwitchPro;
    if (ieq(s, "steamdeck"))      return DeviceKind::SteamDeck;
    if (ieq(s, "spatial"))        return DeviceKind::Spatial;
    if (ieq(s, "touch"))          return DeviceKind::Touch;
    if (ieq(s, "xrhand"))         return DeviceKind::XrHand;
    if (ieq(s, "adaptive"))       return DeviceKind::Adaptive;
    return DeviceKind::Unknown;
}

[[nodiscard]] inline Scheme scheme_from(const char* s) noexcept {
    if (ieq(s, "keymouse")) return Scheme::KeyMouse;
    if (ieq(s, "touch"))    return Scheme::Touch;
    if (ieq(s, "xr"))       return Scheme::Xr;
    return Scheme::Gamepad;
}

[[nodiscard]] inline uint16_t feature_from(const char* s) noexcept {
    if (ieq(s, "rumble"))     return feat::Rumble;
    if (ieq(s, "haptics"))    return feat::Haptics;
    if (ieq(s, "gyro"))       return feat::Gyro;
    if (ieq(s, "accel"))      return feat::Accel;
    if (ieq(s, "touchpad"))   return feat::Touchpad;
    if (ieq(s, "adaptive"))   return feat::Adaptive;
    if (ieq(s, "lightbar"))   return feat::Lightbar;
    if (ieq(s, "playerleds")) return feat::PlayerLeds;
    if (ieq(s, "mute"))       return feat::MuteButton;
    if (ieq(s, "paddles"))    return feat::Paddles;
    if (ieq(s, "spatial6dof"))return feat::Spatial6Dof;
    if (ieq(s, "handtrack"))  return feat::HandTrack;
    if (ieq(s, "touchscreen"))return feat::Touchscreen;
    if (ieq(s, "pointer"))    return feat::Pointer;
    if (ieq(s, "keyboard"))   return feat::Keyboard;
    return feat::None;
}

[[nodiscard]] inline uint8_t semantic_from(const char* s) noexcept {
    struct Pair { const char* n; uint8_t v; };
    static constexpr Pair table[] = {
        {"south", sem::South}, {"east", sem::East}, {"west", sem::West}, {"north", sem::North},
        {"l1", sem::L1}, {"r1", sem::R1}, {"l2", sem::L2}, {"r2", sem::R2},
        {"l3", sem::L3}, {"r3", sem::R3}, {"back", sem::Back}, {"start", sem::Start},
        {"guide", sem::Guide}, {"dup", sem::DUp}, {"ddown", sem::DDown},
        {"dleft", sem::DLeft}, {"dright", sem::DRight},
        {"touchpad", sem::TouchpadClick}, {"mute", sem::Mute},
        {"paddle1", sem::Paddle1}, {"paddle2", sem::Paddle2},
        {"paddle3", sem::Paddle3}, {"paddle4", sem::Paddle4},
        {"pinch", sem::Pinch}, {"gaze", sem::Gaze},
    };
    for (const Pair& p : table) if (ieq(s, p.n)) return p.v;
    return 0xFF;
}

[[nodiscard]] inline const char* semantic_name(uint8_t v) noexcept {
    static constexpr const char* names[] = {
        "south", "east", "west", "north", "l1", "r1", "l2", "r2", "l3", "r3",
        "back", "start", "guide", "dup", "ddown", "dleft", "dright",
        "touchpad", "mute", "paddle1", "paddle2", "paddle3", "paddle4", "pinch", "gaze"
    };
    return v < sem::Count ? names[v] : "?";
}

[[nodiscard]] inline const char* kind_name(DeviceKind k) noexcept {
    switch (k) {
        case DeviceKind::KeyboardMouse: return "keyboard_mouse";
        case DeviceKind::GamepadStandard: return "gamepad";
        case DeviceKind::DualSense: return "dualsense";
        case DeviceKind::DualShock: return "dualshock";
        case DeviceKind::Xbox: return "xbox";
        case DeviceKind::SwitchPro: return "switch";
        case DeviceKind::SteamDeck: return "steamdeck";
        case DeviceKind::Spatial: return "spatial";
        case DeviceKind::Touch: return "touch";
        case DeviceKind::XrHand: return "xrhand";
        case DeviceKind::Adaptive: return "adaptive";
        default: return "unknown";
    }
}

[[nodiscard]] inline const char* scheme_name(Scheme s) noexcept {
    switch (s) {
        case Scheme::KeyMouse: return "keymouse";
        case Scheme::Touch: return "touch";
        case Scheme::Xr: return "xr";
        default: return "gamepad";
    }
}

// ---------------------------------------------------------------------------
//  DeviceDatabase
// ---------------------------------------------------------------------------
class DeviceDatabase {
public:
    bool load(const char* path) noexcept {
        std::FILE* f = std::fopen(path, "rb");
        if (!f) return false;
        char line[512];
        DeviceProfile* cur = nullptr;
        bool ok = true;
        while (std::fgets(line, sizeof line, f)) {
            char* p = line;
            while (*p == ' ' || *p == '\t') ++p;
            if (*p == '#' || *p == '\n' || *p == '\r' || *p == 0) continue;
            // strip trailing newline
            for (char* q = p; *q; ++q) if (*q == '\n' || *q == '\r') { *q = 0; break; }

            if (std::strncmp(p, "DEVICE", 6) == 0 && (p[6] == ' ' || p[6] == '\t')) {
                if (count_ >= kMaxProfiles) { ok = false; break; }
                cur = &profiles_[count_++];
                *cur = DeviceProfile{};
                // DEVICE <id> <display name...>
                char* id = p + 7;
                while (*id == ' ') ++id;
                char* sp = id;
                while (*sp && *sp != ' ') ++sp;
                const size_t idlen = static_cast<size_t>(sp - id);
                std::snprintf(cur->id, sizeof cur->id, "%.*s", static_cast<int>(idlen < kIdLen - 1 ? idlen : kIdLen - 1), id);
                while (*sp == ' ') ++sp;
                std::snprintf(cur->name, sizeof cur->name, "%s", sp);
                continue;
            }
            if (!cur) continue;
            if (std::strncmp(p, "END", 3) == 0) { cur = nullptr; continue; }

            char* key = p;
            char* val = std::strchr(p, ' ');
            if (!val) continue;
            *val++ = 0;
            while (*val == ' ') ++val;

            if (ieq(key, "kind")) {
                cur->kind = kind_from(val);
            } else if (ieq(key, "scheme")) {
                cur->scheme = scheme_from(val);
            } else if (ieq(key, "match")) {
                parse_match(cur, val);
            } else if (ieq(key, "features")) {
                char buf[256];
                std::snprintf(buf, sizeof buf, "%s", val);
                for (char* tok = buf; tok && *tok;) {
                    char* comma = std::strchr(tok, ',');
                    if (comma) *comma = 0;
                    cur->features = static_cast<uint16_t>(cur->features | feature_from(tok));
                    tok = comma ? comma + 1 : nullptr;
                }
            } else if (ieq(key, "layout")) {
                parse_layout(cur, val);
            } else if (ieq(key, "axes")) {
                // axes lx=0,ly=1,rx=2,ry=3,lt=4,rt=5
                char buf[256];
                std::snprintf(buf, sizeof buf, "%s", val);
                for (char* tok = buf; tok && *tok;) {
                    char* comma = std::strchr(tok, ',');
                    if (comma) *comma = 0;
                    char* eq = std::strchr(tok, '=');
                    if (eq) {
                        *eq = 0;
                        const int idx = std::atoi(eq + 1);
                        const uint8_t a = axis_semantic(tok);
                        if (a < kMaxAxes && idx >= 0 && idx < 64)
                            cur->axis_map[a] = static_cast<uint8_t>(idx);
                    }
                    tok = comma ? comma + 1 : nullptr;
                }
            } else if (ieq(key, "deadzone")) {
                float in = 0.18f, out = 0.12f;
                std::sscanf(val, "%f %f", &in, &out);
                cur->deadzone_in = in;
                cur->deadzone_out = out;
            } else if (ieq(key, "look_speed")) {
                cur->look_speed = static_cast<float>(std::atof(val));
            } else if (ieq(key, "invert_y")) {
                cur->invert_y = std::atoi(val) != 0;
            } else if (ieq(key, "priority")) {
                cur->priority = static_cast<uint8_t>(std::atoi(val));
            }
        }
        std::fclose(f);
        return ok && count_ > 0;
    }

    [[nodiscard]] uint32_t count() const noexcept { return count_; }
    [[nodiscard]] const DeviceProfile& at(uint32_t i) const noexcept { return profiles_[i]; }

    [[nodiscard]] const DeviceProfile* find_id(const char* id) const noexcept {
        for (uint32_t i = 0; i < count_; ++i)
            if (ieq(profiles_[i].id, id)) return &profiles_[i];
        return nullptr;
    }

    // Matching order (highest score wins; ties broken by declaration order, then
    // priority). Every step is what SDL does, plus the two web mappings.
    [[nodiscard]] const DeviceProfile* resolve(const DeviceDescriptor& d) const noexcept {
        const uint32_t name_crc = crc16(d.name);
        int best = -1;
        int best_score = -1;
        for (uint32_t i = 0; i < count_; ++i) {
            const DeviceProfile& p = profiles_[i];
            int score = -1;
            const bool bus_ok = p.bus_mask == 0 || (d.bus != Bus::Unknown &&
                                                    ((p.bus_mask >> static_cast<uint8_t>(d.bus)) & 1u));
            if (d.vid && p.vid && d.vid == p.vid && d.pid == p.pid && bus_ok) score = 100;
            else if (d.vid && p.vid && d.vid == p.vid && d.pid == p.pid)      score = 85;
            else if (d.vid && p.vid && d.vid == p.vid && p.pid == 0)          score = 70;
            else if (p.name_crc && p.name_crc == name_crc)                    score = 55;
            else if (!d.vid && p.name[0] && d.name[0] && ieq(p.name, d.name)) score = 52;
            else if (p.name[0] && d.name[0] && icontains(d.name, p.name))     score = 40;
            else if (d.standard_mapping && p.kind == DeviceKind::GamepadStandard) score = 20;
            else if (d.xr_standard_mapping && p.scheme == Scheme::Xr)         score = 25;
            else if (d.hinted_kind != DeviceKind::Unknown && p.kind == d.hinted_kind &&
                     p.vid == 0 && p.name_crc == 0)                           score = 30;
            if (score < 0) continue;
            score += p.priority;
            if (score > best_score || (score == best_score && best >= 0 &&
                                       p.priority > profiles_[best].priority)) {
                best_score = score;
                best = static_cast<int>(i);
            }
        }
        if (best >= 0) return &profiles_[static_cast<uint32_t>(best)];
        // Last resort: an unrecognised device still gets a working control set.
        // This is the whole point of "auto-configured" - a player must never be
        // left without controls because their pad is not in the database yet.
        for (uint32_t i = 0; i < count_; ++i)
            if (ieq(profiles_[i].id, "generic-standard-gamepad")) return &profiles_[i];
        return count_ ? &profiles_[0] : nullptr;
    }

private:
    static uint8_t axis_semantic(const char* s) noexcept {
        if (ieq(s, "lx")) return 0;
        if (ieq(s, "ly")) return 1;
        if (ieq(s, "rx")) return 2;
        if (ieq(s, "ry")) return 3;
        if (ieq(s, "lt")) return 4;
        if (ieq(s, "rt")) return 5;
        return 0xFF;
    }

    static void parse_match(DeviceProfile* p, const char* val) noexcept {
        char buf[256];
        std::snprintf(buf, sizeof buf, "%s", val);
        for (char* tok = buf; tok && *tok;) {
            char* sp = std::strchr(tok, ' ');
            if (sp) *sp = 0;
            char* eq = std::strchr(tok, '=');
            if (eq) {
                *eq = 0;
                const char* v = eq + 1;
                if (ieq(tok, "vid"))       p->vid = hex16(v);
                else if (ieq(tok, "pid"))  p->pid = hex16(v);
                else if (ieq(tok, "bus")) {
                    if (ieq(v, "usb"))            p->bus_mask = static_cast<uint8_t>(p->bus_mask | (1u << static_cast<uint8_t>(Bus::Usb)));
                    else if (ieq(v, "bluetooth"))  p->bus_mask = static_cast<uint8_t>(p->bus_mask | (1u << static_cast<uint8_t>(Bus::Bluetooth)));
                    else if (ieq(v, "virtual"))    p->bus_mask = static_cast<uint8_t>(p->bus_mask | (1u << static_cast<uint8_t>(Bus::Virtual)));
                } else if (ieq(tok, "crc")) {
                    p->name_crc = hex16(v);
                } else if (ieq(tok, "name")) {
                    // name=<crc of the following quoted-free token> is not used;
                    // a literal name lives in the DEVICE header instead.
                }
            }
            tok = sp ? sp + 1 : nullptr;
        }
    }

    static void parse_layout(DeviceProfile* p, const char* val) noexcept {
        char buf[512];
        std::snprintf(buf, sizeof buf, "%s", val);
        for (char* tok = buf; tok && *tok;) {
            char* comma = std::strchr(tok, ',');
            if (comma) *comma = 0;
            char* colon = std::strchr(tok, ':');
            if (colon) {
                *colon = 0;
                const uint8_t s = semantic_from(tok);
                const char* phys = colon + 1;
                if (s < sem::Count) {
                    Binding b;
                    if (phys[0] == 'b') {
                        b.src = Src::Button;
                        b.index = static_cast<uint8_t>(std::atoi(phys + 1));
                    } else if (phys[0] == 'h') {
                        b.src = Src::Hat;
                        b.index = static_cast<uint8_t>(std::atoi(phys + 1));   // hat index
                        const char* dot = std::strchr(phys, '.');
                        b.hat = static_cast<uint8_t>(dot ? std::atoi(dot + 1) : 0);
                    } else if (phys[0] == 'a') {
                        b.src = Src::AxisPlus;
                        b.index = static_cast<uint8_t>(std::atoi(phys + 1));
                        b.pivot = 0;
                    } else if (phys[0] == '-') {           // -a4 : inverted axis binding
                        b.src = Src::AxisMinus;
                        b.index = static_cast<uint8_t>(std::atoi(phys + 2));
                        b.pivot = 0;
                    }
                    p->buttons[s] = b;
                }
            }
            tok = comma ? comma + 1 : nullptr;
        }
    }

    DeviceProfile profiles_[kMaxProfiles] = {};
    uint32_t      count_ = 0;
};

// ---------------------------------------------------------------------------
//  coverage report - "is every action reachable on this device?"
//  This is the mechanical definition of *auto-configured perfectly*: the sim
//  may only consume actions that the active profile can actually produce.
// ---------------------------------------------------------------------------
enum : uint32_t { ActFire = 1u << 0, ActFireLeft = 1u << 1, ActSwap = 1u << 2, ActCrouch = 1u << 3,
                  ActSprint = 1u << 4, ActVenom = 1u << 5, ActMount = 1u << 6, ActInteract = 1u << 7,
                  ActMove = 1u << 8, ActLook = 1u << 9 };
inline constexpr uint32_t kAllActions = 0x3FFu;

[[nodiscard]] inline uint32_t profile_coverage(const DeviceProfile& p) noexcept {
    uint32_t m = 0;
    const auto has = [&](uint8_t s) { return p.buttons[s].src != Src::None; };
    // Every scheme must be able to move and look. On gamepads that is the two
    // sticks; on touch it is the virtual stick + drag area; on XR it is
    // hand-drag + gaze.
    if (p.scheme == Scheme::Gamepad) {
        // mirrors InputRouter::read_actions exactly - if these drift, the test
        // "every semantic action is bound" fails before a player notices
        if (has(sem::R2)) m |= ActFire;
        if (has(sem::L2)) m |= ActFireLeft;
        if (has(sem::North)) m |= ActSwap;
        if (has(sem::West))  m |= ActCrouch;
        if (has(sem::L3))    m |= ActSprint;
        if (has(sem::R3) || has(sem::L1)) m |= ActVenom;
        if (has(sem::Back))  m |= ActMount;
        if (has(sem::Start)) m |= ActInteract;
        m |= ActMove | ActLook;
    } else if (p.scheme == Scheme::Touch) {
        m |= ActMove | ActLook | ActFire | ActFireLeft | ActSwap | ActCrouch | ActSprint | ActVenom |
             ActMount | ActInteract;   // generated layout always provides all ten
    } else if (p.scheme == Scheme::Xr) {
        // gesture set documented in InputRouter::poll_xr:
        //   right pinch fire · left pinch fire_left · double pinch swap
        //   triple pinch interact · long pinch venom · reach out mount
        //   hand forward sprint · hand lowered crouch · wrist offset move · gaze look
        m |= kAllActions;
    } else {  // KeyMouse
        m |= kAllActions;
    }
    return m;
}

} // namespace gridfall::input
