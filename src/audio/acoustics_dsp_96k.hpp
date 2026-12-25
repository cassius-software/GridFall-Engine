#pragma once
// ---------------------------------------------------------------------------
//  Native 96 kHz Acoustics DSP Descriptor & Multi-Listener Split-Screen Core
// ---------------------------------------------------------------------------
//  Zero-allocation, deterministic, presentation-only (never hashed).
//  Includes violent close-range ballistic layers, urban-canyon slap-back tail,
//  Venom dilation transient stretching, sub-bass heartbeat pulse, aggressive
//  sidechain ducking, and sharp slam-back to real-time volume on exit.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace gridfall::audio_96k {

inline constexpr uint32_t kSampleRateHz = 96000;
inline constexpr uint32_t kMaxListeners = 4;

struct GunshotLayerMix {
    float bolt_action_clack  = 0.0f; // mechanical transient
    float sub_punch_body     = 0.0f; // 40-120 Hz chest impact
    float close_muzzle_crack = 0.0f; // near-field blast snap / gas blast
    float urban_canyon_tail  = 0.0f; // slap-back / exterior reverb tail
    float brass_ping_gain    = 0.0f; // stretched metallic casing transient
    float tail_decay_s       = 0.85f;
    float pitch_scale        = 1.0f;
    float ambiance_duck_gain = 1.0f; // aggressive sidechain duck on ambience
    float ear_pressure_dip_db = 0.0f;
    bool  suppressed         = false;
};

[[nodiscard]] constexpr GunshotLayerMix make_gunshot_layers(bool suppressed, float canyon_factor_01) noexcept {
    GunshotLayerMix m{};
    m.suppressed = suppressed;
    const float cf = std::clamp(canyon_factor_01, 0.0f, 1.0f);
    if (suppressed) {
        m.bolt_action_clack   = 0.85f;
        m.sub_punch_body      = 0.35f;
        m.close_muzzle_crack  = 0.18f;
        m.urban_canyon_tail   = 0.12f * cf;
        m.brass_ping_gain     = 0.65f;
        m.tail_decay_s        = 0.55f + 0.45f * cf;
        m.pitch_scale         = 1.0f;
        m.ambiance_duck_gain  = 0.78f;
    } else {
        m.bolt_action_clack   = 0.60f;
        m.sub_punch_body      = 0.95f;
        m.close_muzzle_crack  = 1.00f;
        m.urban_canyon_tail   = 0.85f * cf;
        m.brass_ping_gain     = 0.45f;
        m.tail_decay_s        = 1.40f + 1.85f * cf;
        m.pitch_scale         = 1.0f;
        m.ambiance_duck_gain  = 0.25f;
    }
    return m;
}

// Hyper-real, violent 96 kHz ballistic mixing envelope aware of Venom dilation & indoor pressure.
[[nodiscard]] constexpr GunshotLayerMix make_violent_gunshot_96k(bool suppressed,
                                                                   float canyon_factor_01,
                                                                   float world_time_scale,
                                                                   bool indoor) noexcept {
    GunshotLayerMix m = make_gunshot_layers(suppressed, canyon_factor_01);
    const float ts = std::clamp(world_time_scale, 0.15f, 1.0f);
    const float dil = 1.0f - ts; // 0 = real-time, 0.8 = deep Venom 0.20x

    if (!suppressed) {
        m.sub_punch_body     = std::min(1.65f, m.sub_punch_body * 1.45f + 0.20f * dil);
        m.close_muzzle_crack = std::min(1.55f, m.close_muzzle_crack * 1.38f);
        m.urban_canyon_tail  = std::min(1.60f, m.urban_canyon_tail * 1.40f + 0.25f * dil);
        m.ear_pressure_dip_db = indoor ? -16.5f : -6.0f;
        m.ambiance_duck_gain = std::max(0.06f, m.ambiance_duck_gain * (1.0f - 0.55f * dil));
    } else {
        m.bolt_action_clack  = std::min(1.30f, m.bolt_action_clack * (1.0f + 0.35f * dil));
        m.ear_pressure_dip_db = indoor ? -4.0f : 0.0f;
    }

    // Dilation stretches mechanical bolt clack, brass ping & canyon reverb tail.
    m.brass_ping_gain = std::min(1.25f, m.brass_ping_gain * (1.0f + 0.65f * dil));
    m.tail_decay_s    = m.tail_decay_s / std::max(0.25f, ts);
    m.pitch_scale     = std::clamp(0.45f + 0.55f * ts, 0.45f, 1.0f);
    return m;
}

struct VenomAudioBusState {
    float heartbeat_hz      = 55.0f;
    float heartbeat_gain    = 0.0f;
    float ambiance_gain     = 1.0f;
    float master_slam_boost = 1.0f; // sharp slam-back transient on Venom exit

    [[nodiscard]] static constexpr VenomAudioBusState compute(float world_time_scale,
                                                              bool slam_exit_pulse) noexcept {
        VenomAudioBusState s{};
        const float ts = std::clamp(world_time_scale, 0.15f, 1.0f);
        const float dil = (1.0f - ts) / 0.80f; // 0..1 normalized over 1.0->0.20x
        s.heartbeat_hz   = 58.0f - 18.0f * std::clamp(dil, 0.0f, 1.0f); // drops 58 -> 40 Hz
        s.heartbeat_gain = std::clamp(dil, 0.0f, 1.0f) * 0.92f;
        s.ambiance_gain  = 1.0f - 0.78f * std::clamp(dil, 0.0f, 1.0f);
        s.master_slam_boost = slam_exit_pulse ? 1.48f : 1.0f;
        return s;
    }
};

// Closest-point-of-approach check for supersonic N-wave crack synthesis.
[[nodiscard]] inline bool check_nwave_crack(float muzzle_x, float muzzle_z,
                                            float dir_x, float dir_z,
                                            float listener_x, float listener_z,
                                            float proj_speed_mps,
                                            float sound_speed_mps,
                                            float max_miss_m,
                                            float& out_miss_m) noexcept {
    if (proj_speed_mps <= sound_speed_mps) return false;
    const float rx = listener_x - muzzle_x;
    const float rz = listener_z - muzzle_z;
    const float len2 = dir_x * dir_x + dir_z * dir_z;
    if (len2 < 1e-6f) return false;
    const float t = (rx * dir_x + rz * dir_z) / len2;
    if (t <= 0.0f) return false;
    const float cx = muzzle_x + dir_x * t;
    const float cz = muzzle_z + dir_z * t;
    const float dx = listener_x - cx;
    const float dz = listener_z - cz;
    out_miss_m = std::sqrt(dx * dx + dz * dz);
    return out_miss_m <= max_miss_m;
}

struct VehicleCabinAcoustics {
    float early_reflection_ms = 0.0f;
    float ear_pressure_dip_db = 0.0f;

    [[nodiscard]] static constexpr VehicleCabinAcoustics compute(bool inside_cabin, float shot_intensity_01) noexcept {
        if (!inside_cabin) return {0.0f, 0.0f};
        const float i = std::clamp(shot_intensity_01, 0.0f, 1.0f);
        return {4.2f, -14.0f * i};
    }
};

[[nodiscard]] constexpr float pre_detonation_sub_gain(int32_t ms_until_detonation) noexcept {
    if (ms_until_detonation > 200 || ms_until_detonation < 0) return 1.0f;
    if (ms_until_detonation <= 80) return 0.12f;
    const float t = static_cast<float>(ms_until_detonation - 80) / 120.0f;
    return 0.12f + 0.88f * t;
}

[[nodiscard]] constexpr float drone_doppler_pitch(float base_hz,
                                                  float radial_approach_mps,
                                                  float sound_speed_mps = 343.0f) noexcept {
    const float denom = std::max(40.0f, sound_speed_mps - radial_approach_mps);
    return base_hz * (sound_speed_mps / denom);
}

struct ListenerPose {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    bool  active = false;
    bool  in_stealth = false;
};

struct MultiListenerRoute {
    uint8_t primary_listener = 0;
    float   distance_m       = 0.0f;
    float   gain             = 0.0f;
    float   other_duck_gain  = 1.0f;
};

[[nodiscard]] inline MultiListenerRoute route_multi_listener(
    const std::array<ListenerPose, kMaxListeners>& listeners,
    float src_x, float src_y, float src_z,
    float ref_dist_m = 2.0f,
    bool source_is_loud_gunfire = false) noexcept {
    MultiListenerRoute best{};
    float best_d = 1e9f;
    bool found = false;
    bool any_stealth = false;

    for (uint32_t i = 0; i < kMaxListeners; ++i) {
        if (!listeners[i].active) continue;
        any_stealth = any_stealth || listeners[i].in_stealth;
        const float dx = src_x - listeners[i].x;
        const float dy = src_y - listeners[i].y;
        const float dz = src_z - listeners[i].z;
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d < best_d) {
            best_d = d;
            best.primary_listener = static_cast<uint8_t>(i);
            found = true;
        }
    }
    if (!found) return best;
    best.distance_m = best_d;
    best.gain = ref_dist_m / std::max(ref_dist_m, best_d);
    if (source_is_loud_gunfire && any_stealth && !listeners[best.primary_listener].in_stealth) {
        best.other_duck_gain = 0.35f;
    }
    return best;
}

} // namespace gridfall::audio_96k
