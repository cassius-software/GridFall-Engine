#pragma once
// ---------------------------------------------------------------------------
//  Scorpion Venom Modes, Hyper-Real Overdrive Curves, 3-Tier AR Eye Glow &
//  Corporate Compliance Filter
// ---------------------------------------------------------------------------
//  Deterministic integer/POD presentation contracts (zero wall-clock).
// ---------------------------------------------------------------------------

#include <algorithm>
#include <cstdint>

namespace gridfall::modes {

enum class VenomMode : uint8_t {
    Inactive          = 0,
    SoloTimeDilation  = 1, // 1P: world 0.20x, player 0.65x
    CoopReflexBoost   = 2, // 2-4P: real-time world 1.0x + player reflex speed boost
    SharedBriefPulse  = 3, // optional brief co-op synchronized pulse
};

struct VenomParams {
    VenomMode mode          = VenomMode::Inactive;
    uint32_t  world_num     = 1;
    uint32_t  world_den     = 1;
    uint32_t  player_num    = 1;
    uint32_t  player_den    = 1;
    float     damage_mult   = 1.0f;
};

[[nodiscard]] constexpr VenomParams resolve_venom_mode(bool venom_active,
                                                       uint8_t player_count,
                                                       bool shared_brief_pulse = false) noexcept {
    if (!venom_active) return {VenomMode::Inactive, 1, 1, 1, 1, 1.0f};
    if (player_count <= 1) {
        return {VenomMode::SoloTimeDilation, 1, 5, 13, 20, 1.75f}; // 0.20x world, 0.65x player
    }
    if (shared_brief_pulse) {
        return {VenomMode::SharedBriefPulse, 1, 2, 1, 1, 1.35f}; // brief 0.50x shared pulse
    }
    return {VenomMode::CoopReflexBoost, 1, 1, 6, 5, 1.25f}; // real-time world, 1.20x player reflex
}

enum class MoveAction : uint8_t {
    Normal = 0,
    Dive   = 1,
    Slide  = 2,
    Vault  = 3,
};

struct VenomOverdriveOutput {
    float world_scale       = 1.0f;  // ramps 1.0 -> 0.20 in solo Venom
    float player_scale      = 1.0f;  // ramps 1.0 -> 0.65 in solo Venom
    float debris_scale      = 1.0f;  // suspended brass/glass/spark time-scale
    float momentum_boost    = 1.0f;  // dive/slide/vault boost multiplier
    float ev100_punch       = 0.0f;  // exposure punch delta in stops
    float chromatic_aberr   = 0.0f;  // subtle radial edge aberration 0..1
    float desaturation      = 0.0f;  // dry comedown desaturation 0..1
    float comedown_hp_floor = 0.0f;  // 1.0 HP floor while dry comedown active
    bool  slam_exit_pulse   = false; // true on exact exit tick for audio slam-back
    bool  comedown_active   = false;
};

struct VenomOverdriveState {
    float blend            = 0.0f; // 0 = normal, 1 = full overdrive
    float comedown_rem_s   = 0.0f; // harsh dry comedown timer after exit
    bool  was_active       = false;

    VenomOverdriveOutput step(bool venom_active,
                              MoveAction move,
                              float dt_s,
                              uint8_t player_count = 1) noexcept {
        VenomOverdriveOutput out{};
        const float dt = std::clamp(dt_s, 0.0f, 0.1f);
        const bool exiting = was_active && !venom_active;
        was_active = venom_active;

        if (exiting) {
            out.slam_exit_pulse = true;
            comedown_rem_s = 2.4f; // harsh dry comedown window
        }

        if (venom_active) {
            blend = std::min(1.0f, blend + dt * 9.0f); // snappy ~0.11 s ramp-in
            comedown_rem_s = 0.0f;
        } else {
            blend = std::max(0.0f, blend - dt * 14.0f); // crisp slam-back exit
            comedown_rem_s = std::max(0.0f, comedown_rem_s - dt);
        }

        const float target_world  = (player_count <= 1) ? 0.20f : 1.0f;
        const float target_player = (player_count <= 1) ? 0.65f : 1.20f;
        out.world_scale  = 1.0f + (target_world  - 1.0f) * blend;
        out.player_scale = 1.0f + (target_player - 1.0f) * blend;
        out.debris_scale = 1.0f + (((player_count <= 1) ? 0.12f : 0.75f) - 1.0f) * blend;

        float base_mom = 1.0f;
        if (move == MoveAction::Dive)       base_mom = 1.45f;
        else if (move == MoveAction::Slide) base_mom = 1.32f;
        else if (move == MoveAction::Vault) base_mom = 1.25f;
        out.momentum_boost = 1.0f + (base_mom - 1.0f) * (0.35f + 0.65f * blend);

        out.ev100_punch     = 0.85f * blend;
        out.chromatic_aberr = 0.65f * blend;

        if (comedown_rem_s > 0.0f) {
            out.comedown_active = true;
            out.comedown_hp_floor = 1.0f; // harsh 1 HP dry comedown floor
            const float c = std::clamp(comedown_rem_s / 2.4f, 0.0f, 1.0f);
            out.desaturation = 0.72f * c;
            out.ev100_punch -= 0.55f * c;
        }
        return out;
    }
};

enum class ArEyeGlowTier : uint8_t {
    Idle       = 0, // subtle baseline amber/ice reflection
    ActiveMenu = 1, // elevated optical glow when Dark Triad UI open
    VenomNvg   = 2, // emerald/green overdrive waveguide bloom
};

struct ArEyeGlowState {
    ArEyeGlowTier tier      = ArEyeGlowTier::Idle;
    uint8_t       r = 0, g = 0, b = 0;
    float         intensity = 0.0f;
};

[[nodiscard]] constexpr ArEyeGlowState resolve_eye_glow(bool menu_open, bool venom_or_nvg) noexcept {
    if (venom_or_nvg) return {ArEyeGlowTier::VenomNvg,   0, 255,  96, 1.00f};
    if (menu_open)    return {ArEyeGlowTier::ActiveMenu, 255, 180,  40, 0.72f};
    return                   {ArEyeGlowTier::Idle,       90, 160, 220, 0.18f};
}

enum class RedactionVisual : uint8_t {
    None       = 0,
    Monochrome = 1,
    Thermal    = 2,
    MosaicBox  = 3,
};

struct ComplianceFilterState {
    bool            enabled               = false;
    bool            first_person_only     = true;
    RedactionVisual impact_frame_visual   = RedactionVisual::None;
    bool            redact_impact_now     = false;

    [[nodiscard]] constexpr bool should_apply(bool is_first_person, bool is_impact_frame) const noexcept {
        if (!enabled) return false;
        if (first_person_only && !is_first_person) return false;
        return is_impact_frame && (impact_frame_visual != RedactionVisual::None);
    }
};

} // namespace gridfall::modes
