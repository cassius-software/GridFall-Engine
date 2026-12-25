// ===========================================================================
//  input/transport.hpp - the platform-independent half of every input transport
//
//  A transport turns what an OS hands us (HID report bytes, evdev events,
//  XInput state, WM_INPUT keyboard/mouse records, Web Gamepad snapshots) into
//  the router's RawInput, and turns the game's ControllerState back into the
//  device's output report. The OS-specific halves - opening a node, reading a
//  handle, ioctls, LoadLibrary - live in transport_linux.hpp and
//  transport_win32.hpp and do nothing except move bytes into the decoders
//  below. Keeping every decoder here, free of OS headers, means each one is
//  unit-tested on every host (tests/test_m3_input.cpp [transport]) and the
//  JS port in the studio can be checked against the same golden bytes.
//
//  Output convention (shared by every decoder): the W3C "standard" gamepad
//  layout, which every gamepad profile in content/data/input_profiles.cfg
//  uses - buttons by w3c:: index, axes 0..3 = sticks in [-1, 1] with +y DOWN,
//  axis 4 = L2 and axis 5 = R2 in [0, 1].
//
//  Protocol facts (report ids, byte offsets, bit masks, CRC seeds, evdev and
//  virtual-key codes) are public interface facts. DualSense layouts were
//  cross-checked against SDL's zlib-licensed HIDAPI driver; no code was taken
//  from any source. See docs/THIRD_PARTY.md.
// ===========================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "devices.hpp"
#include "dualsense_edge_hid.hpp"
#include "input_router.hpp"

namespace gridfall::input::transport {

// ---------------------------------------------------------------------------
//  shared vocabulary
// ---------------------------------------------------------------------------
namespace w3c {
enum : uint8_t {
    South = 0, East = 1, West = 2, North = 3, L1 = 4, R1 = 5, L2 = 6, R2 = 7,
    Back = 8, Start = 9, L3 = 10, R3 = 11, DUp = 12, DDown = 13, DLeft = 14, DRight = 15,
    Guide = 16, Touchpad = 17, Mute = 18, Paddle1 = 19, Paddle2 = 20, Paddle3 = 21, Paddle4 = 22,
};
} // namespace w3c

namespace axis {
enum : uint8_t { LX = 0, LY = 1, RX = 2, RY = 3, L2 = 4, R2 = 5 };
} // namespace axis

// keyboard+mouse RawInput puts the mouse buttons in `buttons`
namespace mouse {
enum : uint32_t { Left = 1u << 0, Right = 1u << 1, Middle = 1u << 2 };
} // namespace mouse

enum class Decode : uint8_t { Ok = 0, Short, UnknownReport, BadCrc };

[[nodiscard]] constexpr const char* decode_name(Decode d) noexcept {
    switch (d) {
        case Decode::Ok:            return "ok";
        case Decode::Short:         return "short";
        case Decode::UnknownReport: return "unknown-report";
        case Decode::BadCrc:        return "bad-crc";
    }
    return "?";
}

// 8-bit stick, 0x80 centre -> [-1, 1]; both ends reach exactly +-1.
[[nodiscard]] inline float stick_u8(uint8_t v) noexcept {
    const float c = static_cast<float>(v) - 128.0f;
    return v < 128 ? c * (1.0f / 128.0f) : c * (1.0f / 127.0f);
}
// signed 16-bit stick -> [-1, 1]
[[nodiscard]] inline float stick_s16(int16_t v) noexcept {
    const float f = static_cast<float>(v);
    return v < 0 ? f * (1.0f / 32768.0f) : f * (1.0f / 32767.0f);
}
[[nodiscard]] inline float unit_u8(uint8_t v) noexcept { return static_cast<float>(v) * (1.0f / 255.0f); }

// 8-way hat (0 = N, clockwise, >= 8 = centred) -> d-pad button bits
[[nodiscard]] inline uint32_t hat_to_buttons(uint8_t hat) noexcept {
    // bit 0 up, 1 down, 2 left, 3 right
    static constexpr uint8_t kDirs[8] = {0x1, 0x9, 0x8, 0xA, 0x2, 0x6, 0x4, 0x5};
    if (hat > 7) return 0;
    const uint8_t d = kDirs[hat];
    uint32_t b = 0;
    if (d & 0x1) b |= 1u << w3c::DUp;
    if (d & 0x2) b |= 1u << w3c::DDown;
    if (d & 0x4) b |= 1u << w3c::DLeft;
    if (d & 0x8) b |= 1u << w3c::DRight;
    return b;
}
[[nodiscard]] inline uint8_t buttons_to_hat(uint32_t b) noexcept {
    const bool u = b >> w3c::DUp & 1u, d = b >> w3c::DDown & 1u;
    const bool l = b >> w3c::DLeft & 1u, r = b >> w3c::DRight & 1u;
    if (u && r) return 1;
    if (d && r) return 3;
    if (d && l) return 5;
    if (u && l) return 7;
    if (u) return 0;
    if (r) return 2;
    if (d) return 4;
    if (l) return 6;
    return 8;
}

[[nodiscard]] inline int16_t le16s(const uint8_t* p) noexcept {
    return static_cast<int16_t>(static_cast<uint16_t>(p[0] | (p[1] << 8)));
}
inline void put_le16(uint8_t* p, int16_t v) noexcept {
    const uint16_t u = static_cast<uint16_t>(v);
    p[0] = static_cast<uint8_t>(u & 0xFF);
    p[1] = static_cast<uint8_t>(u >> 8);
}

// ===========================================================================
//  1. DualSense / DualSense Edge input reports
//
//     USB   0x01, 64 bytes: common state at [1..]
//     BT    0x31, 78 bytes: common state at [2..], CRC32(0xA1 + [0..73]) at [74..77]
//     BT    0x01, 10 bytes: "simple" report sent until the host reads feature
//                           report 0x05 - sticks, buttons and triggers only
//
//     common state (offsets from its start):
//       [0..3] LX LY RX RY   [4] L2   [5] R2   [6] counter
//       [7]  low nibble hat, 0x10 square, 0x20 cross, 0x40 circle, 0x80 triangle
//       [8]  0x01 L1, 0x02 R1, 0x04 L2, 0x08 R2, 0x10 create, 0x20 options,
//            0x40 L3, 0x80 R3
//       [9]  0x01 PS, 0x02 touchpad click, 0x04 mute;
//            Edge: 0x10 left Fn, 0x20 right Fn, 0x40 left paddle, 0x80 right paddle
//       [15..20] gyro x/y/z  int16 LE, 16 counts per deg/s (uncalibrated raw,
//                            +-2000 deg/s full scale; SDL's PS5 driver scales
//                            raw by 64 into its 1024-per-deg/s calibrated unit)
//       [21..26] accel x/y/z int16 LE, 8192 counts per g     (uncalibrated)
// ===========================================================================
inline constexpr uint8_t  kDsInputUsbId = 0x01;
inline constexpr uint8_t  kDsInputBtId  = 0x31;
inline constexpr uint32_t kDsInputUsbSize = 64;
inline constexpr uint32_t kDsInputBtSize  = 78;
inline constexpr uint32_t kDsInputBtSimpleSize = 10;
inline constexpr float    kGyroCountsPerDps = 16.0f;
inline constexpr float    kAccelCountsPerG  = 8192.0f;
inline constexpr float    kDegToRad = 0.017453292519943295f;
inline constexpr float    kStandardGravity = 9.80665f;

// The device-side view of one input report: what a controller would send.
// Used by the loopback "virtual controller" and by the golden fixture.
struct PadSnapshot {
    uint8_t  lx = 128, ly = 128, rx = 128, ry = 128;
    uint8_t  l2 = 0, r2 = 0;
    uint32_t buttons = 0;       // w3c bits (d-pad bits are folded into the hat)
    int16_t  gyro[3] = {0, 0, 0};
    int16_t  accel[3] = {0, 0, 0};
    uint8_t  counter = 0;
};

namespace detail {
inline void decode_ds_buttons(const uint8_t* s, bool edge, RawInput& out) noexcept {
    uint32_t b = hat_to_buttons(static_cast<uint8_t>(s[7] & 0x0F));
    if (s[7] & 0x10) b |= 1u << w3c::West;
    if (s[7] & 0x20) b |= 1u << w3c::South;
    if (s[7] & 0x40) b |= 1u << w3c::East;
    if (s[7] & 0x80) b |= 1u << w3c::North;
    if (s[8] & 0x01) b |= 1u << w3c::L1;
    if (s[8] & 0x02) b |= 1u << w3c::R1;
    if (s[8] & 0x04) b |= 1u << w3c::L2;
    if (s[8] & 0x08) b |= 1u << w3c::R2;
    if (s[8] & 0x10) b |= 1u << w3c::Back;
    if (s[8] & 0x20) b |= 1u << w3c::Start;
    if (s[8] & 0x40) b |= 1u << w3c::L3;
    if (s[8] & 0x80) b |= 1u << w3c::R3;
    if (s[9] & 0x01) b |= 1u << w3c::Guide;
    if (s[9] & 0x02) b |= 1u << w3c::Touchpad;
    if (s[9] & 0x04) b |= 1u << w3c::Mute;
    if (edge) {
        if (s[9] & 0x80) b |= 1u << w3c::Paddle1;   // right back paddle
        if (s[9] & 0x40) b |= 1u << w3c::Paddle2;   // left back paddle
        if (s[9] & 0x20) b |= 1u << w3c::Paddle3;   // right Fn
        if (s[9] & 0x10) b |= 1u << w3c::Paddle4;   // left Fn
    }
    out.buttons = b;
}

inline void decode_ds_common(const uint8_t* s, bool edge, RawInput& out) noexcept {
    out.kind = DeviceKind::DualSense;
    out.axes[axis::LX] = stick_u8(s[0]);
    out.axes[axis::LY] = stick_u8(s[1]);
    out.axes[axis::RX] = stick_u8(s[2]);
    out.axes[axis::RY] = stick_u8(s[3]);
    out.axes[axis::L2] = unit_u8(s[4]);
    out.axes[axis::R2] = unit_u8(s[5]);
    decode_ds_buttons(s, edge, out);
    constexpr float kGyro = kDegToRad / kGyroCountsPerDps;
    constexpr float kAccel = kStandardGravity / kAccelCountsPerG;
    for (int i = 0; i < 3; ++i) {
        out.gyro[i] = static_cast<float>(le16s(&s[15 + 2 * i])) * kGyro;
        out.accel[i] = static_cast<float>(le16s(&s[21 + 2 * i])) * kAccel;
    }
}

inline void encode_ds_common(uint8_t* s, const PadSnapshot& p) noexcept {
    s[0] = p.lx; s[1] = p.ly; s[2] = p.rx; s[3] = p.ry;
    s[4] = p.l2; s[5] = p.r2; s[6] = p.counter;
    const uint32_t b = p.buttons;
    uint8_t b0 = buttons_to_hat(b);
    if (b >> w3c::West & 1u)  b0 |= 0x10;
    if (b >> w3c::South & 1u) b0 |= 0x20;
    if (b >> w3c::East & 1u)  b0 |= 0x40;
    if (b >> w3c::North & 1u) b0 |= 0x80;
    uint8_t b1 = 0;
    if (b >> w3c::L1 & 1u)    b1 |= 0x01;
    if (b >> w3c::R1 & 1u)    b1 |= 0x02;
    if ((b >> w3c::L2 & 1u) || p.l2 > 0) b1 |= 0x04;
    if ((b >> w3c::R2 & 1u) || p.r2 > 0) b1 |= 0x08;
    if (b >> w3c::Back & 1u)  b1 |= 0x10;
    if (b >> w3c::Start & 1u) b1 |= 0x20;
    if (b >> w3c::L3 & 1u)    b1 |= 0x40;
    if (b >> w3c::R3 & 1u)    b1 |= 0x80;
    uint8_t b2 = 0;
    if (b >> w3c::Guide & 1u)    b2 |= 0x01;
    if (b >> w3c::Touchpad & 1u) b2 |= 0x02;
    if (b >> w3c::Mute & 1u)     b2 |= 0x04;
    if (b >> w3c::Paddle4 & 1u)  b2 |= 0x10;
    if (b >> w3c::Paddle3 & 1u)  b2 |= 0x20;
    if (b >> w3c::Paddle2 & 1u)  b2 |= 0x40;
    if (b >> w3c::Paddle1 & 1u)  b2 |= 0x80;
    s[7] = b0; s[8] = b1; s[9] = b2;
    for (int i = 0; i < 3; ++i) {
        put_le16(&s[15 + 2 * i], p.gyro[i]);
        put_le16(&s[21 + 2 * i], p.accel[i]);
    }
}
} // namespace detail

// Decodes any DualSense input report. `out` is only written on Decode::Ok, so a
// corrupt Bluetooth packet can never inject a phantom input.
[[nodiscard]] inline Decode decode_dualsense(const uint8_t* r, size_t n, bool edge, RawInput& out) noexcept {
    if (n < 1) return Decode::Short;
    if (r[0] == kDsInputUsbId) {
        if (n >= kDsInputUsbSize) {
            RawInput tmp{};
            detail::decode_ds_common(&r[1], edge, tmp);
            out = tmp;
            return Decode::Ok;
        }
        if (n >= kDsInputBtSimpleSize) {                 // Bluetooth, before enhanced mode
            RawInput tmp{};
            tmp.kind = DeviceKind::DualSense;
            const uint8_t* s = &r[1];
            tmp.axes[axis::LX] = stick_u8(s[0]);
            tmp.axes[axis::LY] = stick_u8(s[1]);
            tmp.axes[axis::RX] = stick_u8(s[2]);
            tmp.axes[axis::RY] = stick_u8(s[3]);
            tmp.axes[axis::L2] = unit_u8(s[7]);
            tmp.axes[axis::R2] = unit_u8(s[8]);
            // same bit layout as the common state, shifted: [4] faces+hat, [5] shoulders, [6] PS/pad
            const uint8_t shim[10] = {0, 0, 0, 0, 0, 0, 0, s[4], s[5], static_cast<uint8_t>(s[6] & 0x03)};
            detail::decode_ds_buttons(shim, false, tmp);
            out = tmp;
            return Decode::Ok;
        }
        return Decode::Short;
    }
    if (r[0] == kDsInputBtId) {
        if (n < kDsInputBtSize) return Decode::Short;
        const uint32_t want = crc32_bt(kBtInputSeed, r, kDsInputBtSize - 4);
        const uint32_t got = static_cast<uint32_t>(r[74]) | (static_cast<uint32_t>(r[75]) << 8) |
                             (static_cast<uint32_t>(r[76]) << 16) | (static_cast<uint32_t>(r[77]) << 24);
        if (want != got) return Decode::BadCrc;
        RawInput tmp{};
        detail::decode_ds_common(&r[2], edge, tmp);
        out = tmp;
        return Decode::Ok;
    }
    return Decode::UnknownReport;
}

// Device side: builds the input report a controller on `bus` would send.
inline uint32_t encode_dualsense_input(uint8_t out[kDsInputBtSize], const PadSnapshot& p, Bus bus,
                                       uint8_t bt_seq = 0) noexcept {
    std::memset(out, 0, kDsInputBtSize);
    if (bus == Bus::Bluetooth) {
        out[0] = kDsInputBtId;
        out[1] = static_cast<uint8_t>((bt_seq & 0x0F) << 4);
        detail::encode_ds_common(&out[2], p);
        const uint32_t crc = crc32_bt(kBtInputSeed, out, kDsInputBtSize - 4);
        for (int i = 0; i < 4; ++i) out[74 + i] = static_cast<uint8_t>((crc >> (8 * i)) & 0xFF);
        return kDsInputBtSize;
    }
    out[0] = kDsInputUsbId;
    detail::encode_ds_common(&out[1], p);
    return kDsInputUsbSize;
}

// ---------------------------------------------------------------------------
//  Output report, device side: what a controller would make of our bytes.
//  The loopback tests and the WebHID parity gate decode with this.
// ---------------------------------------------------------------------------
struct OutputView {
    Bus      bus = Bus::Unknown;
    uint8_t  motor_left = 0, motor_right = 0;
    uint8_t  mute_led = 0;
    uint8_t  trigger_right[11] = {};
    uint8_t  trigger_left[11] = {};
    uint8_t  led_r = 0, led_g = 0, led_b = 0;
    uint8_t  player_leds = 0;
    uint8_t  valid0 = 0, valid1 = 0;
    uint8_t  bt_seq = 0;
};

[[nodiscard]] inline Decode parse_output_report(const uint8_t* r, size_t n, OutputView& v) noexcept {
    const uint8_t* p = nullptr;      // payload with the same indexing as the USB report
    OutputView t{};
    if (n >= kUsbReportSize && r[0] == kUsbReportId) {
        t.bus = Bus::Usb;
        p = r;
    } else if (n >= kBtReportSize && r[0] == kBtReportId) {
        const uint32_t want = crc32_bt(kBtOutputSeed, r, kBtReportSize - 4);
        const uint32_t got = static_cast<uint32_t>(r[74]) | (static_cast<uint32_t>(r[75]) << 8) |
                             (static_cast<uint32_t>(r[76]) << 16) | (static_cast<uint32_t>(r[77]) << 24);
        if (want != got) return Decode::BadCrc;
        if (r[2] != 0x10) return Decode::UnknownReport;
        t.bus = Bus::Bluetooth;
        t.bt_seq = static_cast<uint8_t>(r[1] >> 4);
        p = r + (kBtPayloadOffset - 1);              // so p[1] is the first payload byte
    } else {
        return n < kUsbReportSize ? Decode::Short : Decode::UnknownReport;
    }
    t.valid0 = p[off::ValidFlags0];
    t.valid1 = p[off::ValidFlags1];
    t.motor_right = p[off::MotorRight];
    t.motor_left = p[off::MotorLeft];
    t.mute_led = p[off::MuteLed];
    std::memcpy(t.trigger_right, &p[off::TriggerRight], 11);
    std::memcpy(t.trigger_left, &p[off::TriggerLeft], 11);
    t.player_leds = p[off::PlayerLeds];
    t.led_r = p[off::LedR];
    t.led_g = p[off::LedG];
    t.led_b = p[off::LedB];
    v = t;
    return Decode::Ok;
}

// ---------------------------------------------------------------------------
//  DualSenseSession: one controller on one byte transport (hidraw fd, Win32
//  HID handle, loopback). Learns the bus from the first valid input report
//  unless the OS already told us, and keeps the Bluetooth output sequence.
// ---------------------------------------------------------------------------
struct DualSenseSession {
    Bus      bus = Bus::Unknown;
    bool     edge = false;
    bool     have_state = false;
    uint8_t  out_seq = 0;
    RawInput state{};
    uint32_t ok = 0, bad_crc = 0, short_reports = 0, unknown = 0;
    uint8_t  last_out[kBtReportSize] = {};
    uint32_t last_out_size = 0;

    void reset(Bus b, bool is_edge) noexcept {
        *this = DualSenseSession{};
        bus = b;
        edge = is_edge;
    }

    Decode feed(const uint8_t* r, size_t n) noexcept {
        const Decode d = decode_dualsense(r, n, edge, state);
        switch (d) {
            case Decode::Ok:
                ++ok;
                have_state = true;
                if (bus == Bus::Unknown) {
                    if (r[0] == kDsInputBtId || n == kDsInputBtSimpleSize) bus = Bus::Bluetooth;
                    else bus = Bus::Usb;
                }
                break;
            case Decode::BadCrc: ++bad_crc; break;
            case Decode::Short:  ++short_reports; break;
            default:             ++unknown; break;
        }
        return d;
    }

    // Builds the output report for the session's bus into last_out and returns
    // its size (48 USB / 78 BT). An unknown bus gets the USB form, which is
    // also what a Bluetooth pad still in simple mode is safest left with.
    uint32_t build_output(const ControllerState& st, ballistics::WeaponId left, ballistics::WeaponId right,
                          const HapticMix& mix) noexcept {
        uint8_t usb[kUsbReportSize];
        build_usb_report(usb, left, right, mix, st);
        if (bus == Bus::Bluetooth) {
            last_out_size = build_bt_report(last_out, usb, out_seq);
            out_seq = static_cast<uint8_t>((out_seq + 1) & 0x0F);
        } else {
            std::memset(last_out, 0, sizeof last_out);
            std::memcpy(last_out, usb, kUsbReportSize);
            last_out_size = kUsbReportSize;
        }
        return last_out_size;
    }
};

// ===========================================================================
//  2. XInput (Windows) - the XINPUT_GAMEPAD struct, our own declaration of the
//     documented layout so no SDK header or import library is needed.
// ===========================================================================
struct XInputGamepad {
    uint16_t buttons = 0;
    uint8_t  left_trigger = 0, right_trigger = 0;
    int16_t  thumb_lx = 0, thumb_ly = 0, thumb_rx = 0, thumb_ry = 0;
};
struct XInputStateRaw {          // XINPUT_STATE
    uint32_t      packet = 0;
    XInputGamepad pad{};
};
struct XInputVibrationRaw {      // XINPUT_VIBRATION
    uint16_t left = 0, right = 0;
};

namespace xi {
enum : uint16_t {
    DUp = 0x0001, DDown = 0x0002, DLeft = 0x0004, DRight = 0x0008,
    Start = 0x0010, Back = 0x0020, L3 = 0x0040, R3 = 0x0080,
    LB = 0x0100, RB = 0x0200, Guide = 0x0400,   // Guide only via ordinal 100 (XInputGetStateEx)
    A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000,
};
inline constexpr uint8_t kTriggerThreshold = 30;   // XINPUT_GAMEPAD_TRIGGER_THRESHOLD
} // namespace xi

inline void decode_xinput(const XInputGamepad& g, RawInput& out) noexcept {
    RawInput t{};
    t.kind = DeviceKind::Xbox;
    t.axes[axis::LX] = stick_s16(g.thumb_lx);
    t.axes[axis::LY] = -stick_s16(g.thumb_ly);         // XInput is +y up; W3C is +y down
    t.axes[axis::RX] = stick_s16(g.thumb_rx);
    t.axes[axis::RY] = -stick_s16(g.thumb_ry);
    t.axes[axis::L2] = unit_u8(g.left_trigger);
    t.axes[axis::R2] = unit_u8(g.right_trigger);
    struct Map { uint16_t xi; uint8_t w3c; };
    static constexpr Map kMap[] = {
        {xi::A, w3c::South}, {xi::B, w3c::East}, {xi::X, w3c::West}, {xi::Y, w3c::North},
        {xi::LB, w3c::L1}, {xi::RB, w3c::R1}, {xi::Back, w3c::Back}, {xi::Start, w3c::Start},
        {xi::L3, w3c::L3}, {xi::R3, w3c::R3}, {xi::DUp, w3c::DUp}, {xi::DDown, w3c::DDown},
        {xi::DLeft, w3c::DLeft}, {xi::DRight, w3c::DRight}, {xi::Guide, w3c::Guide},
    };
    uint32_t b = 0;
    for (const Map& m : kMap) if (g.buttons & m.xi) b |= 1u << m.w3c;
    if (g.left_trigger > xi::kTriggerThreshold) b |= 1u << w3c::L2;
    if (g.right_trigger > xi::kTriggerThreshold) b |= 1u << w3c::R2;
    t.buttons = b;
    out = t;
}

// Xbox pads have two plain motors: bass -> left (low frequency), snap -> right.
[[nodiscard]] inline XInputVibrationRaw xinput_vibration(const HapticMix& mix) noexcept {
    return {static_cast<uint16_t>(mix.bass * 257u), static_cast<uint16_t>(mix.snap * 257u)};
}

// ===========================================================================
//  3. Keyboard + mouse: one accumulator fed by evdev KEY/REL events or by
//     WM_INPUT RAWKEYBOARD/RAWMOUSE records.
// ===========================================================================
struct KeyMouseAccum {
    uint16_t keys = 0;
    uint32_t buttons = 0;
    float    dx = 0.0f, dy = 0.0f;
    int32_t  abs_x = 0, abs_y = 0;   // last absolute position (remote desktop / tablets)
    bool     have_abs = false;

    void key(uint16_t bit, bool down) noexcept {
        keys = static_cast<uint16_t>(down ? (keys | bit) : (keys & ~bit));
    }
    void button(uint32_t bit, bool down) noexcept { buttons = down ? (buttons | bit) : (buttons & ~bit); }
    // Fills the keyboard/mouse part of a RawInput and consumes the deltas.
    void take(RawInput& out) noexcept {
        out.kind = DeviceKind::KeyboardMouse;
        out.keys = keys;
        out.buttons = buttons;
        out.mouse_dx = dx;
        out.mouse_dy = dy;
        dx = dy = 0.0f;
    }
    void release_all() noexcept { keys = 0; buttons = 0; dx = dy = 0.0f; have_abs = false; }
};

// Linux evdev key codes (input-event-codes.h values; public ABI numbers)
namespace evk {
enum : uint16_t {
    Esc = 1, Tab = 15, Q = 16, W = 17, E = 18, R = 19, A = 30, S = 31, D = 32, F = 33, G = 34,
    LeftCtrl = 29, LeftShift = 42, V = 47, LeftAlt = 56, Space = 57, RightCtrl = 97, RightShift = 54,
    RightAlt = 100,
    BtnLeft = 0x110, BtnRight = 0x111, BtnMiddle = 0x112,
    BtnSouth = 0x130, BtnEast = 0x131, BtnC = 0x132, BtnNorth = 0x133, BtnWest = 0x134, BtnZ = 0x135,
    BtnTL = 0x136, BtnTR = 0x137, BtnTL2 = 0x138, BtnTR2 = 0x139, BtnSelect = 0x13a, BtnStart = 0x13b,
    BtnMode = 0x13c, BtnThumbL = 0x13d, BtnThumbR = 0x13e,
    BtnDpadUp = 0x220, BtnDpadDown = 0x221, BtnDpadLeft = 0x222, BtnDpadRight = 0x223,
    BtnTriggerHappy1 = 0x2c0,
};
} // namespace evk

// Windows virtual-key codes (WinUser.h values; public ABI numbers)
namespace vk {
enum : uint16_t {
    Tab = 0x09, Shift = 0x10, Control = 0x11, Menu = 0x12, Escape = 0x1B, Space = 0x20,
    A = 'A', D = 'D', E = 'E', F = 'F', G = 'G', Q = 'Q', R = 'R', S = 'S', V = 'V', W = 'W',
    LShift = 0xA0, RShift = 0xA1, LControl = 0xA2, RControl = 0xA3, LMenu = 0xA4, RMenu = 0xA5,
};
} // namespace vk

[[nodiscard]] inline uint16_t key_bit_from_evdev(uint16_t code) noexcept {
    switch (code) {
        case evk::W: return key::W;     case evk::A: return key::A;
        case evk::S: return key::S;     case evk::D: return key::D;
        case evk::Q: return key::Q;     case evk::E: return key::E;
        case evk::R: return key::R;     case evk::F: return key::F;
        case evk::G: return key::G;     case evk::V: return key::V;
        case evk::Space: return key::Space;
        case evk::LeftCtrl: case evk::RightCtrl: return key::Ctrl;
        case evk::LeftShift: case evk::RightShift: return key::Shift;
        case evk::LeftAlt: case evk::RightAlt: return key::Alt;
        case evk::Tab: return key::Tab;
        case evk::Esc: return key::Esc;
        default: return 0;
    }
}

[[nodiscard]] inline uint16_t key_bit_from_vk(uint16_t code) noexcept {
    switch (code) {
        case vk::W: return key::W;     case vk::A: return key::A;
        case vk::S: return key::S;     case vk::D: return key::D;
        case vk::Q: return key::Q;     case vk::E: return key::E;
        case vk::R: return key::R;     case vk::F: return key::F;
        case vk::G: return key::G;     case vk::V: return key::V;
        case vk::Space: return key::Space;
        case vk::Control: case vk::LControl: case vk::RControl: return key::Ctrl;
        case vk::Shift: case vk::LShift: case vk::RShift: return key::Shift;
        case vk::Menu: case vk::LMenu: case vk::RMenu: return key::Alt;
        case vk::Tab: return key::Tab;
        case vk::Escape: return key::Esc;
        default: return 0;
    }
}

// WM_INPUT, RIM_TYPEKEYBOARD: RAWKEYBOARD.VKey and .Flags (RI_KEY_BREAK = 1)
inline void raw_keyboard(KeyMouseAccum& acc, uint16_t vkey, uint16_t flags) noexcept {
    const uint16_t bit = key_bit_from_vk(vkey);
    if (bit) acc.key(bit, (flags & 0x01u) == 0);
}

// WM_INPUT, RIM_TYPEMOUSE: RAWMOUSE.usFlags, .usButtonFlags, .lLastX/.lLastY
namespace rim {
enum : uint16_t {
    MoveAbsolute = 0x0001,
    LeftDown = 0x0001, LeftUp = 0x0002, RightDown = 0x0004, RightUp = 0x0008,
    MiddleDown = 0x0010, MiddleUp = 0x0020,
};
} // namespace rim
inline void raw_mouse(KeyMouseAccum& acc, uint16_t us_flags, uint16_t button_flags,
                      int32_t last_x, int32_t last_y) noexcept {
    if (us_flags & rim::MoveAbsolute) {
        // absolute (RDP, pen tablets): 0..65535 virtual-desktop coordinates -
        // difference consecutive samples so look speed matches a real mouse
        if (acc.have_abs) {
            acc.dx += static_cast<float>(last_x - acc.abs_x) * (1.0f / 32.0f);
            acc.dy += static_cast<float>(last_y - acc.abs_y) * (1.0f / 32.0f);
        }
        acc.abs_x = last_x;
        acc.abs_y = last_y;
        acc.have_abs = true;
    } else {
        acc.dx += static_cast<float>(last_x);
        acc.dy += static_cast<float>(last_y);
    }
    if (button_flags & rim::LeftDown)   acc.button(mouse::Left, true);
    if (button_flags & rim::LeftUp)     acc.button(mouse::Left, false);
    if (button_flags & rim::RightDown)  acc.button(mouse::Right, true);
    if (button_flags & rim::RightUp)    acc.button(mouse::Right, false);
    if (button_flags & rim::MiddleDown) acc.button(mouse::Middle, true);
    if (button_flags & rim::MiddleUp)   acc.button(mouse::Middle, false);
}

// ===========================================================================
//  4. evdev (Linux) - a stream of {type, code, value} grouped by SYN_REPORT
//
//  Face buttons: the kernel's drivers do not agree on what BTN_NORTH (0x133)
//  and BTN_WEST (0x134) mean. hid-playstation and hid-nintendo are positional
//  (0x133 = top button), while xpad keeps the legacy letter aliases (0x133 is
//  BTN_X, which on an Xbox pad is the LEFT button). FaceLabels picks which.
// ===========================================================================
namespace ev {
enum : uint16_t { Syn = 0, Key = 1, Rel = 2, Abs = 3, Msc = 4 };
enum : uint16_t { SynReport = 0, SynDropped = 3 };
enum : uint16_t { RelX = 0, RelY = 1, RelWheel = 8 };
enum : uint16_t {
    AbsX = 0x00, AbsY = 0x01, AbsZ = 0x02, AbsRX = 0x03, AbsRY = 0x04, AbsRZ = 0x05,
    AbsGas = 0x09, AbsBrake = 0x0a, AbsHat0X = 0x10, AbsHat0Y = 0x11,
};
inline constexpr uint32_t kAbsCount = 0x40;
} // namespace ev

struct EvdevEvent {
    uint16_t type = 0, code = 0;
    int32_t  value = 0;
};

struct AbsInfo {
    int32_t minimum = 0, maximum = 0, flat = 0, resolution = 0;
    bool    present = false;
};

enum class EvdevRole : uint8_t { Gamepad = 0, Motion, KeyboardMouse };
enum class FaceLabels : uint8_t { Positional = 0, XboxLetters };

struct EvdevDecoder {
    EvdevRole  role = EvdevRole::Gamepad;
    FaceLabels faces = FaceLabels::Positional;
    AbsInfo    abs[ev::kAbsCount] = {};
    int32_t    abs_value[ev::kAbsCount] = {};
    RawInput   pending{};          // being assembled since the last SYN_REPORT
    RawInput   committed{};        // the last complete frame
    KeyMouseAccum km{};            // KeyboardMouse role
    KeyMouseAccum km_pending{};
    bool       dropping = false;   // after SYN_DROPPED until the next SYN_REPORT
    bool       needs_resync = false;
    uint32_t   frames = 0, dropped_events = 0;

    void configure(EvdevRole r, FaceLabels f) noexcept {
        *this = EvdevDecoder{};
        role = r;
        faces = f;
    }
    void set_abs(uint16_t code, int32_t mn, int32_t mx, int32_t flat = 0, int32_t res = 0) noexcept {
        if (code >= ev::kAbsCount) return;
        abs[code] = {mn, mx, flat, res, true};
    }

    // Normalises an absolute axis using its reported range. Sticks map the
    // range midpoint to 0; triggers map minimum to 0.
    [[nodiscard]] float norm_stick(uint16_t code) const noexcept {
        const AbsInfo& a = abs[code];
        if (!a.present || a.maximum <= a.minimum) return 0.0f;
        const float lo = static_cast<float>(a.minimum), hi = static_cast<float>(a.maximum);
        const float mid = (lo + hi) * 0.5f, half = (hi - lo) * 0.5f;
        float v = (static_cast<float>(abs_value[code]) - mid) / half;
        return v < -1.0f ? -1.0f : (v > 1.0f ? 1.0f : v);
    }
    [[nodiscard]] float norm_trigger(uint16_t code) const noexcept {
        const AbsInfo& a = abs[code];
        if (!a.present || a.maximum <= a.minimum) return 0.0f;
        const float v = (static_cast<float>(abs_value[code]) - static_cast<float>(a.minimum)) /
                        (static_cast<float>(a.maximum) - static_cast<float>(a.minimum));
        return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    }

    [[nodiscard]] int32_t gamepad_button_index(uint16_t code) const noexcept {
        switch (code) {
            case evk::BtnSouth: return w3c::South;
            case evk::BtnEast:  return w3c::East;
            case evk::BtnNorth: return faces == FaceLabels::XboxLetters ? w3c::West : w3c::North;
            case evk::BtnWest:  return faces == FaceLabels::XboxLetters ? w3c::North : w3c::West;
            case evk::BtnTL:    return w3c::L1;
            case evk::BtnTR:    return w3c::R1;
            case evk::BtnTL2:   return w3c::L2;
            case evk::BtnTR2:   return w3c::R2;
            case evk::BtnSelect: return w3c::Back;
            case evk::BtnStart: return w3c::Start;
            case evk::BtnMode:  return w3c::Guide;
            case evk::BtnThumbL: return w3c::L3;
            case evk::BtnThumbR: return w3c::R3;
            case evk::BtnDpadUp: return w3c::DUp;
            case evk::BtnDpadDown: return w3c::DDown;
            case evk::BtnDpadLeft: return w3c::DLeft;
            case evk::BtnDpadRight: return w3c::DRight;
            default:
                // paddles / extra buttons arrive as BTN_TRIGGER_HAPPY1.. on most drivers
                if (code >= evk::BtnTriggerHappy1 && code < evk::BtnTriggerHappy1 + 4)
                    return w3c::Paddle1 + (code - evk::BtnTriggerHappy1);
                return -1;
        }
    }

    void apply_abs_to_pending() noexcept {
        if (role == EvdevRole::Motion) {
            // hid-playstation's motion node: ABS_X/Y/Z accel (res = counts per g),
            // ABS_RX/RY/RZ gyro (res = counts per deg/s)
            for (int i = 0; i < 3; ++i) {
                const AbsInfo& ga = abs[ev::AbsRX + i];
                const AbsInfo& aa = abs[ev::AbsX + i];
                pending.gyro[i] = (ga.present && ga.resolution > 0)
                    ? static_cast<float>(abs_value[ev::AbsRX + i]) / static_cast<float>(ga.resolution) * kDegToRad
                    : 0.0f;
                pending.accel[i] = (aa.present && aa.resolution > 0)
                    ? static_cast<float>(abs_value[ev::AbsX + i]) / static_cast<float>(aa.resolution) * kStandardGravity
                    : 0.0f;
            }
            return;
        }
        pending.axes[axis::LX] = norm_stick(ev::AbsX);
        pending.axes[axis::LY] = norm_stick(ev::AbsY);
        pending.axes[axis::RX] = norm_stick(ev::AbsRX);
        pending.axes[axis::RY] = norm_stick(ev::AbsRY);
        // triggers: ABS_Z/ABS_RZ on hid-playstation and xpad, ABS_BRAKE/ABS_GAS on some
        pending.axes[axis::L2] = abs[ev::AbsZ].present ? norm_trigger(ev::AbsZ) : norm_trigger(ev::AbsBrake);
        pending.axes[axis::R2] = abs[ev::AbsRZ].present ? norm_trigger(ev::AbsRZ) : norm_trigger(ev::AbsGas);
        // drivers that only report analog triggers get the digital bit from the
        // same threshold XInput uses, so every transport agrees on L2/R2 bits
        if (!digital_l2_ && pending.axes[axis::L2] > kTriggerDigital)
            pending.buttons |= 1u << w3c::L2;
        else if (!digital_l2_) pending.buttons &= ~(1u << w3c::L2);
        if (!digital_r2_ && pending.axes[axis::R2] > kTriggerDigital)
            pending.buttons |= 1u << w3c::R2;
        else if (!digital_r2_) pending.buttons &= ~(1u << w3c::R2);
        // hat -> d-pad bits (drivers without BTN_DPAD_*)
        uint32_t b = pending.buttons & ~((1u << w3c::DUp) | (1u << w3c::DDown) | (1u << w3c::DLeft) | (1u << w3c::DRight));
        b |= hat_dpad_;
        if (abs[ev::AbsHat0X].present || abs[ev::AbsHat0Y].present) {
            const int32_t hx = abs_value[ev::AbsHat0X], hy = abs_value[ev::AbsHat0Y];
            if (hx < 0) b |= 1u << w3c::DLeft;
            if (hx > 0) b |= 1u << w3c::DRight;
            if (hy < 0) b |= 1u << w3c::DUp;
            if (hy > 0) b |= 1u << w3c::DDown;
        }
        pending.buttons = b;
    }

    // Feeds one event. Returns true when a SYN_REPORT completed a frame.
    bool feed(const EvdevEvent& e) noexcept {
        if (dropping) {
            // the kernel's contract after SYN_DROPPED: discard everything up to
            // and including the next SYN_REPORT, then re-query device state
            ++dropped_events;
            if (e.type == ev::Syn && e.code == ev::SynReport) { dropping = false; needs_resync = true; }
            return false;
        }
        switch (e.type) {
            case ev::Syn:
                if (e.code == ev::SynDropped) { dropping = true; return false; }
                if (e.code == ev::SynReport) { commit(); return true; }
                return false;
            case ev::Key: {
                const bool down = e.value != 0;            // 2 = autorepeat: still down
                if (role == EvdevRole::KeyboardMouse) {
                    if (e.code == evk::BtnLeft) km_pending.button(mouse::Left, down);
                    else if (e.code == evk::BtnRight) km_pending.button(mouse::Right, down);
                    else if (e.code == evk::BtnMiddle) km_pending.button(mouse::Middle, down);
                    else if (const uint16_t bit = key_bit_from_evdev(e.code)) km_pending.key(bit, down);
                    return false;
                }
                const int32_t idx = gamepad_button_index(e.code);
                if (idx < 0) return false;
                if (idx == w3c::L2) digital_l2_ = true;
                if (idx == w3c::R2) digital_r2_ = true;
                const uint32_t bit = 1u << idx;
                if (idx >= w3c::DUp && idx <= w3c::DRight)
                    hat_dpad_ = down ? (hat_dpad_ | bit) : (hat_dpad_ & ~bit);
                pending.buttons = down ? (pending.buttons | bit) : (pending.buttons & ~bit);
                return false;
            }
            case ev::Rel:
                if (role == EvdevRole::KeyboardMouse) {
                    if (e.code == ev::RelX) km_pending.dx += static_cast<float>(e.value);
                    else if (e.code == ev::RelY) km_pending.dy += static_cast<float>(e.value);
                }
                return false;
            case ev::Abs:
                if (e.code < ev::kAbsCount) abs_value[e.code] = e.value;
                return false;
            default:
                return false;
        }
    }

    // The backend calls this after re-reading key and axis state (EVIOCGKEY /
    // EVIOCGABS) following a SYN_DROPPED.
    void resync(const uint32_t pressed_w3c_buttons, const int32_t* abs_values, uint32_t abs_n) noexcept {
        for (uint32_t i = 0; i < abs_n && i < ev::kAbsCount; ++i) abs_value[i] = abs_values[i];
        pending.buttons = pressed_w3c_buttons;
        hat_dpad_ = pressed_w3c_buttons &
                    ((1u << w3c::DUp) | (1u << w3c::DDown) | (1u << w3c::DLeft) | (1u << w3c::DRight));
        needs_resync = false;
        commit();
    }

    // Returns the latest frame (keyboard/mouse: consumes accumulated motion).
    void take(RawInput& out) noexcept {
        if (role == EvdevRole::KeyboardMouse) { km.take(out); return; }
        out = committed;
    }

private:
    static constexpr float kTriggerDigital = static_cast<float>(xi::kTriggerThreshold) / 255.0f;
    uint32_t hat_dpad_ = 0;
    bool     digital_l2_ = false, digital_r2_ = false;   // device sends BTN_TL2/BTN_TR2 itself

    void commit() noexcept {
        if (role == EvdevRole::KeyboardMouse) {
            km.keys = km_pending.keys;
            km.buttons = km_pending.buttons;
            km.dx += km_pending.dx;
            km.dy += km_pending.dy;
            km_pending.dx = km_pending.dy = 0.0f;
            ++frames;
            return;
        }
        apply_abs_to_pending();
        pending.kind = role == EvdevRole::Motion ? DeviceKind::DualSense : DeviceKind::GamepadStandard;
        committed = pending;
        ++frames;
    }
};

// Merges a motion-sensor frame (hid-playstation exposes gyro/accel on a
// separate evdev node) into the gamepad frame.
inline void merge_motion(RawInput& pad, const RawInput& motion) noexcept {
    for (int i = 0; i < 3; ++i) { pad.gyro[i] = motion.gyro[i]; pad.accel[i] = motion.accel[i]; }
}

// ===========================================================================
//  5. Loopback: an in-memory duplex report pipe. The "device" end pushes
//     input reports and reads output reports; the host end does the reverse.
//     Fixed storage, no allocation, preserves report boundaries like hidraw.
// ===========================================================================
template <uint32_t Slots, uint32_t SlotBytes>
struct ReportPipe {
    uint8_t  data[Slots][SlotBytes] = {};
    uint16_t len[Slots] = {};
    uint32_t head = 0, tail = 0, dropped = 0;

    [[nodiscard]] uint32_t size() const noexcept { return head - tail; }
    bool push(const uint8_t* p, size_t n) noexcept {
        if (n > SlotBytes || size() == Slots) { ++dropped; return false; }
        const uint32_t i = head % Slots;
        std::memcpy(data[i], p, n);
        len[i] = static_cast<uint16_t>(n);
        ++head;
        return true;
    }
    bool pop(uint8_t* out, size_t cap, size_t& n) noexcept {
        if (size() == 0) return false;
        const uint32_t i = tail % Slots;
        n = len[i] < cap ? len[i] : cap;
        std::memcpy(out, data[i], n);
        ++tail;
        return true;
    }
};

struct Loopback {
    ReportPipe<64, 80> to_host;      // device -> host (input reports)
    ReportPipe<64, 80> to_device;    // host -> device (output reports)
};

} // namespace gridfall::input::transport
