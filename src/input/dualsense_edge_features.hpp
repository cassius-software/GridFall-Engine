#pragma once
// ===========================================================================
//  input/dualsense_edge_features.hpp - Full DualSense Edge + Universal Gamepad
//  feature extension layer (zero modification to dualsense_edge_hid.hpp golden)
//
//  Adds:
//    * Extended adaptive-trigger modes: Off, Feedback, SlopeFeedback,
//      MultiPositionFeedback, Weapon, Vibration, MultiPositionVibration
//    * Firearm-state trigger mapping (striker, DA/SA decocked, empty/malfunction,
//      recoil recovery, Scorpion Venom surge)
//    * Edge-exclusive state: L-Back / R-Back paddles, FnL / FnR, onboard
//      hardware profiles 1-4, replaceable stick-module deadzone/curve metadata,
//      physical trigger-stop switch awareness
//    * 6-axis IMU normalization (16 counts/deg/s gyro, 8192 counts/g accel)
//    * 2-point capacitive touchpad state
//    * Built-in speaker / 3.5 mm jack / dual-channel HD haptics PCM routing
//      descriptor with automatic rumble fallback on non-DualSense gamepads
//    * Universal auto-compatibility descriptor + hot-plug slot router
//      (Xbox, DS4, DualSense, DualSense Edge, Switch Pro, Generic HID, KBM, Touch)
//    * Deterministic USB (0x02, 48 B) & BT (0x31, 78 B, 0xA2 CRC32) framing
// ===========================================================================

#include <array>
#include <cstdint>
#include <cstring>

#include "devices.hpp"
#include "dualsense_edge_hid.hpp"

namespace gridfall::input::edge {

// Extended adaptive-trigger effect IDs (Sony wire format, interface facts only)
enum class ExtTriggerMode : uint8_t {
    Off                    = 0x05,
    Feedback               = 0x21,
    Weapon                 = 0x25,
    Vibration              = 0x26,
    SlopeFeedback          = 0x22, // progressively increasing resistance slope
    MultiPositionFeedback  = 0x23, // 10 independent zone strengths
    MultiPositionVibration = 0x27, // 10 independent zone vibration amplitudes + Hz
};

struct ExtTriggerProfile {
    ExtTriggerMode mode          = ExtTriggerMode::Off;
    uint8_t        start_zone    = 0;   // 0..9 (Weapon: 2..7)
    uint8_t        end_zone      = 0;   // 1..9 (Weapon: start+1..8)
    uint8_t        start_str     = 0;   // 1..8
    uint8_t        end_str       = 0;   // SlopeFeedback only: 1..8
    uint8_t        frequency_hz  = 0;   // Vibration / MultiPositionVibration
    std::array<uint8_t, 10> zone_strengths{}; // 0..8 per zone for MultiPosition*
};

enum class FirearmTriggerFeel : uint8_t {
    Holstered       = 0,
    Striker         = 1, // crisp wall + clean sear break
    DaSaDecocked    = 2, // heavy progressive DA first pull (SlopeFeedback)
    EmptyDead       = 3, // empty chamber or malfunction -> zero resistance
    RecoilRecovery  = 4, // brief reciprocating reset vibration
    VenomSurge      = 5, // Scorpion Venom overclocked pulse
    MultiStageDetent = 6, // multi-position selector / two-stage trigger
};

enum class TriggerStopPos : uint8_t {
    Full  = 0, // long throw (full adaptive travel)
    Mid   = 1, // medium stop
    Short = 2, // hair-trigger physical stop
};

struct StickModuleCurve {
    float inner_deadzone = 0.08f;
    float outer_deadzone = 0.05f;
    float exponent       = 1.0f; // 1.0 linear, >1.0 precision, <1.0 quick
    uint8_t profile_id   = 1;    // onboard Edge hardware profile 1..4
};

struct EdgeExclusiveState {
    bool    paddle_left_back  = false;
    bool    paddle_right_back = false;
    bool    fn_left           = false;
    bool    fn_right          = false;
    uint8_t hw_profile_id     = 1; // 1..4
    TriggerStopPos stop_l2    = TriggerStopPos::Full;
    TriggerStopPos stop_r2    = TriggerStopPos::Full;
    StickModuleCurve left_stick{};
    StickModuleCurve right_stick{};
};

struct ImuSample {
    int16_t gyro_raw_x = 0, gyro_raw_y = 0, gyro_raw_z = 0; // 16 counts / (deg/s)
    int16_t acc_raw_x  = 0, acc_raw_y  = 0, acc_raw_z  = 0; // 8192 counts / g

    [[nodiscard]] float gyro_dps_x() const noexcept { return static_cast<float>(gyro_raw_x) / 16.0f; }
    [[nodiscard]] float gyro_dps_y() const noexcept { return static_cast<float>(gyro_raw_y) / 16.0f; }
    [[nodiscard]] float gyro_dps_z() const noexcept { return static_cast<float>(gyro_raw_z) / 16.0f; }
    [[nodiscard]] float acc_g_x()    const noexcept { return static_cast<float>(acc_raw_x) / 8192.0f; }
    [[nodiscard]] float acc_g_y()    const noexcept { return static_cast<float>(acc_raw_y) / 8192.0f; }
    [[nodiscard]] float acc_g_z()    const noexcept { return static_cast<float>(acc_raw_z) / 8192.0f; }
};

struct TouchPoint {
    bool     active = false;
    uint8_t  id     = 0;
    uint16_t raw_x  = 0; // 0..1919
    uint16_t raw_y  = 0; // 0..1079

    [[nodiscard]] float norm_x() const noexcept { return static_cast<float>(raw_x) / 1919.0f; }
    [[nodiscard]] float norm_y() const noexcept { return static_cast<float>(raw_y) / 1079.0f; }
};

struct TouchpadState {
    bool       clicked = false;
    TouchPoint p0{};
    TouchPoint p1{};
};

enum class AudioRoute : uint8_t {
    SystemMain   = 0,
    PadSpeaker   = 1,
    PadHeadset35 = 2,
    HdHapticsPcm = 3, // dual-channel voice-coil actuator PCM stream
    RumbleFallback = 4, // standard motor rumble on non-DualSense gamepads
};

struct AudioHapticRouting {
    AudioRoute target_route     = AudioRoute::RumbleFallback;
    bool       headset_plugged  = false;
    bool       speaker_enabled  = false;
    uint8_t    speaker_vol      = 0;   // 0..100
    uint8_t    headset_vol      = 0;   // 0..100
    uint8_t    rumble_low       = 0;   // 0..255 fallback LF motor
    uint8_t    rumble_high      = 0;   // 0..255 fallback HF motor
};

enum class GlyphFamily : uint8_t {
    KeyMouse   = 0,
    Xbox       = 1,
    PlayStation = 2,
    SwitchPro  = 3,
    GenericPad = 4,
    Touch      = 5,
};

struct UniversalCapabilities {
    DeviceKind  kind            = DeviceKind::Unknown;
    GlyphFamily glyphs          = GlyphFamily::GenericPad;
    bool        adaptive_trig   = false;
    bool        hd_haptics      = false;
    bool        lightbar_rgb    = false;
    bool        player_leds     = false;
    bool        mute_led        = false;
    bool        imu_6axis       = false;
    bool        touchpad_2pt    = false;
    bool        edge_paddles    = false;
    bool        edge_fn_buttons = false;
    bool        hw_profiles     = false;
    bool        pad_audio       = false;
};

[[nodiscard]] constexpr UniversalCapabilities caps_for_kind(DeviceKind k, uint16_t pid = 0) noexcept {
    UniversalCapabilities c{};
    c.kind = k;
    switch (k) {
    case DeviceKind::DualSense:
        c.glyphs = GlyphFamily::PlayStation;
        c.adaptive_trig = true;
        c.hd_haptics = true;
        c.lightbar_rgb = true;
        c.player_leds = true;
        c.mute_led = true;
        c.imu_6axis = true;
        c.touchpad_2pt = true;
        c.pad_audio = true;
        if (pid == DUALSENSE_EDGE_PID) {
            c.edge_paddles = true;
            c.edge_fn_buttons = true;
            c.hw_profiles = true;
        }
        break;
    case DeviceKind::DualShock:
        c.glyphs = GlyphFamily::PlayStation;
        c.lightbar_rgb = true;
        c.imu_6axis = true;
        c.touchpad_2pt = true;
        c.pad_audio = true;
        break;
    case DeviceKind::Xbox:
        c.glyphs = GlyphFamily::Xbox;
        break;
    case DeviceKind::SwitchPro:
        c.glyphs = GlyphFamily::SwitchPro;
        c.imu_6axis = true;
        c.hd_haptics = true;
        break;
    case DeviceKind::KeyboardMouse:
        c.glyphs = GlyphFamily::KeyMouse;
        break;
    case DeviceKind::Touch:
        c.glyphs = GlyphFamily::Touch;
        break;
    default:
        c.glyphs = GlyphFamily::GenericPad;
        break;
    }
    return c;
}

// Firearm-operating-state -> Extended adaptive-trigger mapping.
// Respects physical trigger-stop switch position (short stop clamps active travel).
[[nodiscard]] inline ExtTriggerProfile profile_for_firearm(FirearmTriggerFeel feel,
                                                           TriggerStopPos stop = TriggerStopPos::Full) noexcept {
    ExtTriggerProfile p{};
    switch (feel) {
    case FirearmTriggerFeel::Striker:
        p.mode = ExtTriggerMode::Weapon;
        p.start_zone = (stop == TriggerStopPos::Short) ? 2 : 4;
        p.end_zone   = (stop == TriggerStopPos::Short) ? 3 : 6;
        p.start_str  = 6;
        break;
    case FirearmTriggerFeel::DaSaDecocked:
        p.mode = ExtTriggerMode::SlopeFeedback;
        p.start_zone = 1;
        p.end_zone   = (stop == TriggerStopPos::Short) ? 4 : 8;
        p.start_str  = 3;
        p.end_str    = 8;
        break;
    case FirearmTriggerFeel::EmptyDead:
    case FirearmTriggerFeel::Holstered:
        p.mode = ExtTriggerMode::Off;
        break;
    case FirearmTriggerFeel::RecoilRecovery:
        p.mode = ExtTriggerMode::Vibration;
        p.start_zone = 2;
        p.start_str  = 6;
        p.frequency_hz = 14;
        break;
    case FirearmTriggerFeel::VenomSurge:
        p.mode = ExtTriggerMode::MultiPositionVibration;
        p.frequency_hz = 22;
        p.zone_strengths = {0, 2, 4, 6, 7, 8, 8, 7, 6, 5};
        break;
    case FirearmTriggerFeel::MultiStageDetent:
        p.mode = ExtTriggerMode::MultiPositionFeedback;
        p.zone_strengths = {0, 1, 2, 5, 2, 2, 7, 8, 8, 8};
        break;
    }
    return p;
}

// Encodes any of the 7 extended trigger effect blocks into 11 Sony wire bytes.
inline void encode_ext_trigger_block(uint8_t out[11], const ExtTriggerProfile& p) noexcept {
    std::memset(out, 0, 11);
    auto clampu = [](uint32_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : (v > hi ? hi : v); };
    auto put16 = [&](uint32_t at, uint32_t v) {
        out[at]     = static_cast<uint8_t>(v & 0xFFu);
        out[at + 1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    };
    auto put32 = [&](uint32_t at, uint32_t v) {
        for (uint32_t i = 0; i < 4; ++i) out[at + i] = static_cast<uint8_t>((v >> (8u * i)) & 0xFFu);
    };

    out[0] = static_cast<uint8_t>(p.mode);
    switch (p.mode) {
    case ExtTriggerMode::Off:
        break;
    case ExtTriggerMode::Feedback:
    case ExtTriggerMode::Vibration: {
        const uint32_t start = clampu(p.start_zone, 0, 9);
        const uint32_t level = clampu(p.start_str, 1, 8) - 1;
        const uint32_t zones = 0x3FFu & ~((1u << start) - 1u);
        const uint32_t levels = (level * 0x09249249u) & (0x3FFFFFFFu & ~((1u << (3u * start)) - 1u));
        put16(1, zones);
        put32(3, levels);
        if (p.mode == ExtTriggerMode::Vibration) out[9] = static_cast<uint8_t>(clampu(p.frequency_hz, 1, 255));
        break;
    }
    case ExtTriggerMode::Weapon: {
        const uint32_t start = clampu(p.start_zone, 2, 7);
        const uint32_t end   = clampu(p.end_zone, start + 1, 8);
        put16(1, (1u << start) | (1u << end));
        out[3] = static_cast<uint8_t>(clampu(p.start_str, 1, 8) - 1);
        break;
    }
    case ExtTriggerMode::SlopeFeedback: {
        const uint32_t start = clampu(p.start_zone, 0, 8);
        const uint32_t end   = clampu(p.end_zone, start + 1, 9);
        const uint32_t s_str = clampu(p.start_str, 1, 8) - 1;
        const uint32_t e_str = clampu(p.end_str, 1, 8) - 1;
        out[1] = static_cast<uint8_t>((1u << start) | (1u << end));
        out[2] = static_cast<uint8_t>(((start >> 8) & 0xFFu) | ((end >> 8) & 0xFFu));
        out[3] = static_cast<uint8_t>((s_str & 0x07u) | ((e_str & 0x07u) << 3));
        break;
    }
    case ExtTriggerMode::MultiPositionFeedback:
    case ExtTriggerMode::MultiPositionVibration: {
        uint32_t zones = 0;
        uint32_t levels = 0;
        for (uint32_t i = 0; i < 10; ++i) {
            const uint32_t s = clampu(p.zone_strengths[i], 0, 8);
            if (s > 0) {
                zones |= (1u << i);
                levels |= ((s - 1u) & 0x07u) << (3u * i);
            }
        }
        put16(1, zones);
        put32(3, levels);
        if (p.mode == ExtTriggerMode::MultiPositionVibration) {
            out[9] = static_cast<uint8_t>(clampu(p.frequency_hz, 1, 255));
        }
        break;
    }
    }
}

struct EdgeOutputRequest {
    uint8_t           player_slot = 0; // 0..3
    ExtTriggerProfile left_trigger{};
    ExtTriggerProfile right_trigger{};
    uint8_t           led_r = 12, led_g = 38, led_b = 96;
    uint8_t           mute_led = 0; // 0 off, 1 on, 2 pulse
    uint8_t           motor_left = 0;
    uint8_t           motor_right = 0;
    bool              headset_plugged = false;
    bool              speaker_enabled = false;
};

[[nodiscard]] inline AudioHapticRouting resolve_audio_haptics(const UniversalCapabilities& caps,
                                                              const EdgeOutputRequest& req) noexcept {
    AudioHapticRouting r{};
    r.headset_plugged = req.headset_plugged;
    r.speaker_enabled = caps.pad_audio && req.speaker_enabled;
    r.rumble_low  = req.motor_left;
    r.rumble_high = req.motor_right;
    if (caps.hd_haptics && caps.pad_audio) {
        r.target_route = req.headset_plugged ? AudioRoute::PadHeadset35 : AudioRoute::HdHapticsPcm;
        r.speaker_vol = r.speaker_enabled ? 75 : 0;
        r.headset_vol = req.headset_plugged ? 90 : 0;
    } else {
        r.target_route = AudioRoute::RumbleFallback;
    }
    return r;
}

inline uint32_t build_edge_usb_report(uint8_t out[kUsbReportSize],
                                      const EdgeOutputRequest& req,
                                      const UniversalCapabilities& caps) noexcept {
    std::memset(out, 0, kUsbReportSize);
    if (!caps.adaptive_trig && !caps.lightbar_rgb && !caps.player_leds && !caps.mute_led) {
        return 0; // Graceful no-op for non-DualSense controllers
    }
    out[off::ReportId]    = kUsbReportId;
    out[off::ValidFlags0] = static_cast<uint8_t>(caps.adaptive_trig ? 0x0Fu : 0x03u);
    out[off::ValidFlags1] = static_cast<uint8_t>((caps.mute_led ? 0x01u : 0u) |
                                                 (caps.lightbar_rgb ? 0x04u : 0u) |
                                                 (caps.player_leds ? 0x10u : 0u));
    out[off::MotorRight]  = req.motor_right;
    out[off::MotorLeft]   = req.motor_left;
    out[off::MuteLed]     = caps.mute_led ? req.mute_led : 0u;
    if (caps.adaptive_trig) {
        encode_ext_trigger_block(&out[off::TriggerRight], req.right_trigger);
        encode_ext_trigger_block(&out[off::TriggerLeft],  req.left_trigger);
    }
    if (caps.player_leds) {
        out[off::PlayerLeds] = kPlayerLedPattern[req.player_slot & 3u];
        out[off::Brightness] = 0x02;
    }
    if (caps.lightbar_rgb) {
        out[off::LedR] = req.led_r;
        out[off::LedG] = req.led_g;
        out[off::LedB] = req.led_b;
    }
    return kUsbReportSize;
}

inline uint32_t build_edge_bt_report(uint8_t out[kBtReportSize],
                                     const uint8_t usb[kUsbReportSize],
                                     uint8_t sequence = 0) noexcept {
    return build_bt_report(out, usb, sequence); // Reuses verified 0xA2-seeded CRC32 envelope
}

// Universal 4-slot hot-plug router (Players 1..4).
struct HotPlugSlot {
    bool                  connected = false;
    UniversalCapabilities caps{};
};

class UniversalSlotRouter {
public:
    static constexpr uint32_t kMaxSlots = 4;

    int32_t attach(DeviceKind kind, uint16_t pid = 0) noexcept {
        for (uint32_t i = 0; i < kMaxSlots; ++i) {
            if (!slots_[i].connected) {
                slots_[i].connected = true;
                slots_[i].caps = caps_for_kind(kind, pid);
                return static_cast<int32_t>(i);
            }
        }
        return -1;
    }

    void detach(uint32_t slot) noexcept {
        if (slot < kMaxSlots) slots_[slot] = HotPlugSlot{};
    }

    [[nodiscard]] const HotPlugSlot& slot(uint32_t i) const noexcept { return slots_[i]; }

private:
    std::array<HotPlugSlot, kMaxSlots> slots_{};
};

} // namespace gridfall::input::edge
