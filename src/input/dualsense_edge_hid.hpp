// ===========================================================================
//  input/dualsense_edge_hid.hpp - DualSense / DualSense Edge output reports
//
//  Synthesises the controller's output report so the game can drive:
//    * independent adaptive-trigger servo profiles for Kira's two hands
//      (L2 = left weapon, R2 = right weapon), so an asymmetric loadout feels
//      physically different trigger-to-trigger,
//    * the mute-LED amber pulse while ANY agent is inside its 1.5 s radio call
//      window (a diegetic "someone is calling this in" cue),
//    * the lightbar: Scorpion-Venom emerald, 6-star GRID ATU crimson, else noir blue,
//    * voice-coil haptics from a stereo mix bus (low-freq bass / high-freq snap).
//
//  WIRE FORMAT (Sony's DualSense HID output report; every offset below was
//  verified against SDL's zlib-licensed HIDAPI PS5 driver, see THIRD_PARTY.md):
//
//    USB  report 0x02, 48 bytes:
//      [0]      report id
//      [1]      valid flags 0        we set 0x0F: vibration, haptics, R2 + L2 effects
//      [2]      valid flags 1        we set 0x15: mute LED, lightbar colour, player LEDs
//      [3]      right motor (high frequency)
//      [4]      left motor  (low frequency)
//      [5..8]   audio volumes + enable
//      [9]      mute LED  (0x00 off, 0x01 on, 0x02 pulse)
//      [10]     reserved / haptic flags
//      [11..21] RIGHT trigger effect block  (R2)   <-- asserted by tests
//      [22..32] LEFT  trigger effect block  (L2)   <-- asserted by tests
//      [33..38] reserved
//      [39]     valid flags 2
//      [40..41] reserved
//      [42]     lightbar setup
//      [43]     LED brightness
//      [44]     player indicator LEDs
//      [45..47] lightbar R, G, B
//
//    BLUETOOTH report 0x31, 78 bytes:
//      [0]      report id 0x31
//      [1]      sequence tag (increments per packet, high nibble)
//      [2]      0x10 output tag
//      [3..49]  the 47-byte common payload (USB bytes 1..47)
//      [50..73] zero
//      [74..77] CRC32 (little-endian) of the HIDP header byte 0xA2 followed by
//               report bytes [0..73]. The header byte is not sent, but the
//               controller includes it in the check and drops the report if
//               it is missing.
//
//  WS-2 correction: the M2 encoder put the payload at [4] and computed the CRC
//  over [1..73] without the 0xA2 seed - a report a real controller would have
//  discarded. Layout facts are cross-checked against SDL's zlib-licensed HID
//  driver (no code taken; see docs/THIRD_PARTY.md).
//
//  TRIGGER EFFECT BLOCK (11 bytes; modes and packing as publicly documented by
//  John "Nielk1" Klein, interface facts only, see THIRD_PARTY.md):
//      0x05 Off        all zero
//      0x21 Feedback   [1..2] zone mask (u16 LE, 10 zones), [3..6] 3-bit
//                      strength per zone (u32 LE)
//      0x25 Weapon     [1..2] (1<<start_zone)|(1<<end_zone), [3] strength-1
//      0x26 Vibration  [1..2] zone mask, [3..6] 3-bit amplitude per zone,
//                      [9] frequency in Hz
//
//  STATUS.md records what is verified offline (byte layout, CRC, determinism)
//  versus what needs a physical controller (actual servo feel).
// ===========================================================================
#pragma once

#include <cstdint>
#include <cstring>
#include <array>

#include "../core/simd_branchless.hpp"
#include "../physics/ballistics.hpp"

namespace gridfall::input {

inline constexpr uint16_t SONY_VID           = 0x054C;
inline constexpr uint16_t DUALSENSE_PID      = 0x0CE6;
inline constexpr uint16_t DUALSENSE_EDGE_PID = 0x0DF2;

inline constexpr uint32_t kUsbReportSize = 48;
inline constexpr uint32_t kBtReportSize  = 78;
inline constexpr uint8_t  kUsbReportId   = 0x02;
inline constexpr uint8_t  kBtReportId    = 0x31;

// Byte offsets, named so the tests and the driver cannot drift apart.
namespace off {
inline constexpr uint32_t ReportId   = 0;
inline constexpr uint32_t ValidFlags0 = 1;
inline constexpr uint32_t ValidFlags1 = 2;
inline constexpr uint32_t MotorRight  = 3;
inline constexpr uint32_t MotorLeft   = 4;
inline constexpr uint32_t MuteLed     = 9;
inline constexpr uint32_t TriggerRight = 11;   // 11..21
inline constexpr uint32_t TriggerLeft  = 22;   // 22..32
inline constexpr uint32_t ValidFlags2  = 39;
inline constexpr uint32_t LightbarSetup = 42;
inline constexpr uint32_t Brightness    = 43;
inline constexpr uint32_t PlayerLeds    = 44;
inline constexpr uint32_t LedR = 45;
inline constexpr uint32_t LedG = 46;
inline constexpr uint32_t LedB = 47;
} // namespace off

enum class TriggerMode : uint8_t {
    Off       = 0x05,  // no resistance (holstered, menus, blade)
    Feedback  = 0x21,  // constant wall from a zone onward (grenade cylinder)
    Weapon    = 0x25,  // two-stage sear break between two zones (pistol / breacher)
    Vibration = 0x26   // reciprocating bolt kick at a frequency (800 RPM carbine)
};

struct TriggerProfile {
    TriggerMode mode = TriggerMode::Off;
    uint8_t start_zone = 0;   // 0..9 (Weapon: 2..7) where resistance begins
    uint8_t end_zone = 0;     // Weapon only: start+1..8, where the sear releases
    uint8_t strength = 0;     // 1..8 servo torque / vibration amplitude
    uint8_t frequency_hz = 0; // Vibration only: reciprocation rate
};

// Per-weapon servo feel. Derived from ballistic::WeaponId at runtime, but the
// mapping itself is data-shaped so an artist can retune without touching logic.
[[nodiscard]] inline TriggerProfile profile_for_weapon(ballistics::WeaponId id) noexcept {
    switch (id) {
        case ballistics::WeaponId::Suppressed9mm:
            return {TriggerMode::Weapon, 4, 6, 5, 0};        // light, short sear break
        case ballistics::WeaponId::Carbine800:
            // 800 RPM = 13.33 Hz reciprocation; the field is whole Hz -> 13
            return {TriggerMode::Vibration, 3, 0, 7, 13};
        case ballistics::WeaponId::Breacher12ga:
            return {TriggerMode::Weapon, 2, 6, 8, 0};        // long, heavy sear break
        case ballistics::WeaponId::Grenade40mm:
            return {TriggerMode::Feedback, 2, 0, 8, 0};      // cylinder wall
        case ballistics::WeaponId::StructuralCharge:
            return {TriggerMode::Feedback, 1, 0, 6, 0};
        case ballistics::WeaponId::CqcBlade:
        case ballistics::WeaponId::None:
        default:
            return {TriggerMode::Off, 0x00, 0x00, 0x00, 0x00};
    }
}

struct HapticMix {
    uint8_t bass = 0;       // left voice coil, low frequency (Venom heartbeat)
    uint8_t snap = 0;       // right voice coil, high frequency (gunshot transient)
};

struct LightbarState {
    uint8_t r = 12, g = 38, b = 96;   // default noir blue
    uint8_t brightness = 0x02;
    bool    pulse = false;
};

struct ControllerState {
    uint8_t  player_index = 0;        // 0..3 -> 1..4 indicator LEDs
    bool     radio_window_active = false;
    bool     venom_active = false;
    uint32_t heat_tier = 0;           // 0..6
    uint32_t tick = 0;                // simulation tick: drives the lightbar pulses
};

// The DualSense lightbar has no hardware blink mode (lightbar_setup 0x02 is a
// one-shot "fade the boot colour out", not a pulse), so every pulse is driven
// by the host: the colour is re-scaled each report from the simulation tick.
// Integer maths only, so the native driver and the WebHID path in the studio
// emit identical bytes (content/golden/hid_reports.json, gate 21).
struct LightbarColors {
    static constexpr LightbarState kNoir   {12, 38, 96, 0x02, false};
    static constexpr LightbarState kVenom  {0, 255, 64, 0x02, true};    // Scorpion emerald, heartbeat
    static constexpr LightbarState kAtu    {255, 10, 10, 0x02, true};   // top-tier crimson strobe
    static constexpr LightbarState kRadio  {255, 150, 0, 0x02, true};   // amber: a radio call is live
};
inline constexpr uint32_t kPulseVenomTicks = 48;   // 75 bpm heartbeat at 60 Hz
inline constexpr uint32_t kPulseAtuTicks   = 20;   // 3 Hz strobe
inline constexpr uint32_t kPulseRadioTicks = 30;   // 2 Hz: kill the caller before 1.5 s

// Triangle wave 96..255 over `period` ticks (255 at phase 0).
[[nodiscard]] constexpr uint32_t pulse_level(uint32_t tick, uint32_t period) noexcept {
    const uint32_t half = period / 2u;
    const uint32_t phase = tick % period;
    const uint32_t dist = phase < half ? phase : period - phase;   // 0 at the peak
    return 255u - (159u * dist) / half;
}
[[nodiscard]] constexpr uint8_t scale_channel(uint8_t c, uint32_t level) noexcept {
    return static_cast<uint8_t>((static_cast<uint32_t>(c) * level + 127u) / 255u);
}
// Sony's console pattern for the 5 player LEDs (P1 = centre, P2 = inner pair, ...).
inline constexpr uint8_t kPlayerLedPattern[4] = {0x04, 0x0A, 0x15, 0x1B};

// Fills the 11-byte trigger effect block. Out-of-range parameters are clamped
// to the documented ranges instead of producing a block the firmware ignores.
inline void encode_trigger_block(uint8_t* block, const TriggerProfile& p) noexcept {
    std::memset(block, 0, 11);
    block[0] = static_cast<uint8_t>(p.mode);
    auto clampu = [](uint32_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : (v > hi ? hi : v); };
    auto put16 = [&](uint32_t at, uint32_t v) {
        block[at] = static_cast<uint8_t>(v & 0xFF);
        block[at + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    };
    auto put32 = [&](uint32_t at, uint32_t v) {
        for (uint32_t i = 0; i < 4; ++i) block[at + i] = static_cast<uint8_t>((v >> (8 * i)) & 0xFF);
    };
    switch (p.mode) {
        case TriggerMode::Feedback:
        case TriggerMode::Vibration: {
            // zones start..9 are active and each carries the same 3-bit level:
            // the zone mask is the top (10 - start) of 10 bits, and the level
            // word is level * 0x09249249 (a 1 every third bit) cut to the active
            // zones' fields
            const uint32_t start = clampu(p.start_zone, 0, 9);
            const uint32_t level = clampu(p.strength, 1, 8) - 1;
            const uint32_t zones = 0x3FFu & ~((1u << start) - 1u);
            const uint32_t levels = (level * 0x09249249u) & (0x3FFFFFFFu & ~((1u << (3u * start)) - 1u));
            put16(1, zones);
            put32(3, levels);
            if (p.mode == TriggerMode::Vibration) block[9] = static_cast<uint8_t>(clampu(p.frequency_hz, 1, 255));
            break;
        }
        case TriggerMode::Weapon: {
            const uint32_t start = clampu(p.start_zone, 2, 7);
            const uint32_t end = clampu(p.end_zone, start + 1, 8);
            put16(1, (1u << start) | (1u << end));
            block[3] = static_cast<uint8_t>(clampu(p.strength, 1, 8) - 1);
            break;
        }
        case TriggerMode::Off:
        default:
            block[0] = static_cast<uint8_t>(TriggerMode::Off);
            break;
    }
}

// Picks the lightbar for the current game state: Venom > top-tier squad >
// live radio call > noir. Pulsing states are scaled by the tick.
[[nodiscard]] inline LightbarState lightbar_for(const ControllerState& st) noexcept {
    LightbarState lb = LightbarColors::kNoir;
    uint32_t period = 0;
    if (st.venom_active)             { lb = LightbarColors::kVenom; period = kPulseVenomTicks; }
    else if (st.heat_tier >= 6)      { lb = LightbarColors::kAtu;   period = kPulseAtuTicks; }
    else if (st.radio_window_active) { lb = LightbarColors::kRadio; period = kPulseRadioTicks; }
    if (period != 0) {
        const uint32_t level = pulse_level(st.tick, period);
        lb.r = scale_channel(lb.r, level);
        lb.g = scale_channel(lb.g, level);
        lb.b = scale_channel(lb.b, level);
    }
    return lb;
}

// Builds the full 48-byte USB output report. Always in-bounds; never branches on
// hardware presence. Returns the number of bytes written (48).
inline uint32_t build_usb_report(uint8_t out[kUsbReportSize],
                                 ballistics::WeaponId left_weapon,
                                 ballistics::WeaponId right_weapon,
                                 const HapticMix& haptics,
                                 const ControllerState& state) noexcept {
    std::memset(out, 0, kUsbReportSize);
    out[off::ReportId]    = kUsbReportId;
    // valid flags: only the fields we own. The M2 encoder set 0xFF / 0xF7, which
    // also claimed headphone / speaker / mic volume and audio routing with zero
    // values - i.e. it muted the controller's headset jack on every report.
    out[off::ValidFlags0] = 0x0F;   // rumble emulation, audio haptics off, R2 + L2 effects
    out[off::ValidFlags1] = 0x15;   // mic-LED, lightbar colour, player LEDs
    out[off::MotorRight]  = haptics.snap;
    out[off::MotorLeft]   = haptics.bass;
    // amber mute-LED pulse while a sector radio call is in progress (0x02 = pulse)
    out[off::MuteLed]     = state.radio_window_active ? 0x02 : 0x00;
    encode_trigger_block(&out[off::TriggerRight], profile_for_weapon(right_weapon));
    encode_trigger_block(&out[off::TriggerLeft],  profile_for_weapon(left_weapon));

    out[off::ValidFlags2] = 0x00;   // lightbar_setup not claimed: no boot-fade request
    const LightbarState lb = lightbar_for(state);
    out[off::LightbarSetup] = 0x00;
    out[off::Brightness]    = lb.brightness;   // player-LED brightness (0 high .. 2 low)
    out[off::PlayerLeds]    = kPlayerLedPattern[state.player_index & 3u];
    out[off::LedR] = lb.r;
    out[off::LedG] = lb.g;
    out[off::LedB] = lb.b;
    return kUsbReportSize;
}

// CRC32 (IEEE 802.3, reflected) used by the Bluetooth transport trailer.
[[nodiscard]] inline uint32_t crc32_ieee(const uint8_t* data, size_t len) noexcept {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            const uint32_t mask = static_cast<uint32_t>(-static_cast<int32_t>(crc & 1u));
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

// CRC32 of the Bluetooth HIDP transaction header byte followed by `len` bytes.
// Output reports use 0xA2 (DATA | OUTPUT), input reports 0xA1 (DATA | INPUT).
[[nodiscard]] inline uint32_t crc32_bt(uint8_t hidp_header, const uint8_t* data, size_t len) noexcept {
    uint8_t tmp[kBtReportSize + 1];
    if (len > kBtReportSize) len = kBtReportSize;
    tmp[0] = hidp_header;
    std::memcpy(&tmp[1], data, len);
    return crc32_ieee(tmp, len + 1);
}
inline constexpr uint8_t kBtOutputSeed = 0xA2;
inline constexpr uint8_t kBtInputSeed  = 0xA1;
inline constexpr uint32_t kBtPayloadOffset = 3;   // common payload starts at [3]

// Wraps a USB report in the 78-byte Bluetooth report 0x31 envelope.
inline uint32_t build_bt_report(uint8_t out[kBtReportSize], const uint8_t usb[kUsbReportSize],
                                uint8_t sequence = 0) noexcept {
    std::memset(out, 0, kBtReportSize);
    out[0] = kBtReportId;
    out[1] = static_cast<uint8_t>((sequence & 0x0F) << 4);
    out[2] = 0x10;                                           // output tag
    std::memcpy(&out[kBtPayloadOffset], &usb[1], kUsbReportSize - 1);   // [3..49]
    const uint32_t crc = crc32_bt(kBtOutputSeed, out, 74);   // 0xA2 + [0..73]
    out[74] = static_cast<uint8_t>(crc & 0xFF);
    out[75] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    out[76] = static_cast<uint8_t>((crc >> 16) & 0xFF);
    out[77] = static_cast<uint8_t>((crc >> 24) & 0xFF);
    return kBtReportSize;
}

// Convenience: one call per frame synthesises whichever transport is in use.
struct DriverOutput {
    uint8_t usb[kUsbReportSize]{};
    uint8_t bt[kBtReportSize]{};
    uint32_t usb_size = 0;
    uint32_t bt_size = 0;
    uint8_t sequence = 0;

    void build(const ControllerState& state, ballistics::WeaponId left, ballistics::WeaponId right,
               const HapticMix& haptics) noexcept {
        usb_size = build_usb_report(usb, left, right, haptics, state);
        bt_size = build_bt_report(bt, usb, sequence);
        sequence = static_cast<uint8_t>((sequence + 1) & 0x0F);
    }

    [[nodiscard]] bool radio_led_active() const noexcept { return usb[off::MuteLed] == 0x02; }
    [[nodiscard]] LightbarState lightbar() const noexcept {
        return lightbar_from_usb();
    }

private:
    [[nodiscard]] LightbarState lightbar_from_usb() const noexcept {
        LightbarState s;
        s.r = usb[off::LedR];
        s.g = usb[off::LedG];
        s.b = usb[off::LedB];
        s.brightness = usb[off::Brightness];
        s.pulse = false;   // pulses are host-driven: compare reports across ticks
        return s;
    }
};

} // namespace gridfall::input
