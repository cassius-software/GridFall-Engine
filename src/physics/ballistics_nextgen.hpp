#pragma once
// ---------------------------------------------------------------------------
//  Next-Gen External / Terminal Ballistics, Cover-vs-Concealment &
//  Firearm Thermal/Fouling Malfunction Physics (clean-room, zero-allocation)
// ---------------------------------------------------------------------------
//  Zero wall-clock reads, zero commercial firearm trademarks, strict IEEE
//  scalar arithmetic (-ffp-contract=off -fno-fast-math).
// ---------------------------------------------------------------------------

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "../core/detmath.hpp"

namespace gridfall::ballistics_ng {

enum class DragModel : uint8_t {
    G1 = 0, // flat-base spitzer / pistol reference
    G7 = 1, // boat-tail low-drag rifle reference
};

enum class SurfaceMaterial : uint8_t {
    Air            = 0,
    Drywall        = 1, // concealment only for rifle/pistol
    LaminatedGlass = 2, // progressive spider-web + incidence deflection
    AutoSheetSteel = 3, // thin car door/body sheet steel
    Concrete       = 4, // structural reinforced concrete
    EngineBlock    = 5, // hard stop (engine block / armored plate)
};

enum class Malfunction : uint8_t {
    None            = 0,
    FailureToFeed   = 1, // FTF: tap-rack clear
    StovepipeFTE    = 2, // FTE: sweep/rack clear
    DoubleFeed      = 3, // lock-strip-rack-seat clear
    LightStrike     = 4, // tap-rack clear
};

enum class ImpactOutcome : uint8_t {
    Stopped      = 0,
    Penetrated   = 1,
    Deflected    = 2,
};

struct AmmoSpec {
    DragModel drag_model        = DragModel::G7;
    float     bc                = 0.243f;  // ballistic coefficient
    float     mass_kg           = 0.0040f; // 62 gr ≈ 4.0 g
    float     muzzle_vel_mps    = 910.0f;  // reference barrel velocity
    float     ref_barrel_in     = 14.5f;
    float     speed_of_sound_mps = 343.0f;
    bool      subsonic          = false;
};

struct SuppressorState {
    bool  attached              = false;
    float backpressure_factor   = 1.18f; // gas/fouling multiplier
    float poi_shift_mrad_y      = -0.45f;
    float heat_c                = 22.0f;
};

struct FirearmThermalState {
    float       barrel_temp_c   = 22.0f;
    float       fouling         = 0.0f;  // 0..1
    Malfunction malfunction     = Malfunction::None;
    uint32_t    shots_fired     = 0;

    void add_shot(const SuppressorState& sup, float heat_per_shot_c = 6.5f) noexcept {
        ++shots_fired;
        const float mult = sup.attached ? sup.backpressure_factor : 1.0f;
        barrel_temp_c = std::min(750.0f, barrel_temp_c + heat_per_shot_c * mult);
        fouling = std::min(1.0f, fouling + 0.0015f * mult);
    }

    void cool(float dt_s) noexcept {
        if (dt_s <= 0.0f) return;
        const float ambient = 22.0f;
        const float rate = 0.04f; // Newton cooling approximation per second
        barrel_temp_c = ambient + (barrel_temp_c - ambient) * std::max(0.0f, 1.0f - rate * dt_s);
    }

    // Deterministic fouling + thermal threshold check (roll_01 supplied by caller's RNG).
    Malfunction evaluate_malfunction(float roll_01) noexcept {
        if (malfunction != Malfunction::None) return malfunction;
        const float heat_risk = (barrel_temp_c > 350.0f) ? (barrel_temp_c - 350.0f) * 0.0005f : 0.0f;
        const float prob = fouling * 0.08f + heat_risk;
        if (roll_01 >= prob) return Malfunction::None;
        const uint32_t bucket = shots_fired & 3u;
        malfunction = (bucket == 0) ? Malfunction::FailureToFeed
                    : (bucket == 1) ? Malfunction::StovepipeFTE
                    : (bucket == 2) ? Malfunction::DoubleFeed
                                    : Malfunction::LightStrike;
        return malfunction;
    }

    // Tap-rack clears FTF/FTE/LightStrike; double-feed requires full strip-rack sequence.
    bool clear_drill(bool full_strip_rack) noexcept {
        if (malfunction == Malfunction::None) return true;
        if (malfunction == Malfunction::DoubleFeed && !full_strip_rack) return false;
        malfunction = Malfunction::None;
        fouling = std::max(0.0f, fouling - 0.01f);
        return true;
    }
};

struct WindshieldState {
    float damage = 0.0f; // 0 = intact, 1 = heavily spider-webbed/shattered

    void add_hit(float energy_j) noexcept {
        const float delta = std::clamp(energy_j / 2200.0f, 0.05f, 0.45f);
        damage = std::min(1.0f, damage + delta);
    }

    // Returns spider-web opacity stage 0..3 for progressive shader/decal rendering.
    [[nodiscard]] uint8_t spiderweb_stage() const noexcept {
        if (damage <= 0.001f) return 0;
        if (damage < 0.35f)   return 1;
        if (damage < 0.70f)   return 2;
        return 3;
    }
};

struct ImpactResult {
    ImpactOutcome outcome          = ImpactOutcome::Stopped;
    float         residual_vel_mps = 0.0f;
    float         deflection_deg   = 0.0f;
    float         energy_lost_j    = 0.0f;
};

// Mach-indexed G1 / G7 drag coefficient (Cd) lookup tables (clean-room curves).
[[nodiscard]] inline float drag_coeff(DragModel model, float mach) noexcept {
    static constexpr std::array<float, 8> kMach = {0.0f, 0.5f, 0.8f, 0.95f, 1.05f, 1.2f, 2.0f, 3.0f};
    static constexpr std::array<float, 8> kG1   = {0.26f, 0.24f, 0.28f, 0.42f, 0.58f, 0.62f, 0.56f, 0.48f};
    static constexpr std::array<float, 8> kG7   = {0.12f, 0.12f, 0.14f, 0.23f, 0.38f, 0.40f, 0.32f, 0.25f};
    const auto& tbl = (model == DragModel::G1) ? kG1 : kG7;
    if (mach <= kMach.front()) return tbl.front();
    if (mach >= kMach.back())  return tbl.back();
    for (size_t i = 0; i + 1 < kMach.size(); ++i) {
        if (mach <= kMach[i + 1]) {
            const float t = (mach - kMach[i]) / (kMach[i + 1] - kMach[i]);
            return tbl[i] + t * (tbl[i + 1] - tbl[i]);
        }
    }
    return tbl.back();
}

// Barrel-length velocity scaling (~12 m/s per inch delta around ref barrel, clamped safely).
[[nodiscard]] constexpr float scale_muzzle_velocity(const AmmoSpec& ammo, float barrel_in) noexcept {
    const float delta_in = std::clamp(barrel_in - ammo.ref_barrel_in, -8.0f, 12.0f);
    return std::max(150.0f, ammo.muzzle_vel_mps + delta_in * 12.0f);
}

// Transonic destabilization multiplier (peaks in Mach 0.92..1.18 region).
[[nodiscard]] constexpr float transonic_instability(float mach) noexcept {
    if (mach < 0.85f || mach > 1.25f) return 1.0f;
    const float center = 1.02f;
    const float d = std::abs(mach - center) / 0.23f;
    return 1.0f + std::max(0.0f, 1.0f - d) * 0.65f;
}

// One deterministic fixed-dt external ballistics drag step with air-density correction.
[[nodiscard]] inline float step_velocity_drag(const AmmoSpec& ammo,
                                              float vel_mps,
                                              float dt_s,
                                              float air_density_ratio = 1.0f) noexcept {
    if (vel_mps <= 1.0f || dt_s <= 0.0f) return 0.0f;
    const float mach = vel_mps / ammo.speed_of_sound_mps;
    const float cd = drag_coeff(ammo.drag_model, mach);
    const float instab = transonic_instability(mach);
    const float k = (0.00045f * air_density_ratio * cd * instab) / std::max(0.05f, ammo.bc);
    const float decel = k * vel_mps * vel_mps;
    return std::max(0.0f, vel_mps - decel * dt_s);
}

// True iff projectile emits a downrange supersonic N-wave crack.
[[nodiscard]] constexpr bool emits_supersonic_crack(const AmmoSpec& ammo, float vel_mps) noexcept {
    return !ammo.subsonic && vel_mps > ammo.speed_of_sound_mps;
}

// Terminal penetration & incidence-angle deflection across cover vs. concealment materials.
[[nodiscard]] inline ImpactResult resolve_terminal_impact(const AmmoSpec& ammo,
                                                          float vel_mps,
                                                          SurfaceMaterial mat,
                                                          float thickness_m,
                                                          float incidence_deg,
                                                          WindshieldState* glass_opt = nullptr) noexcept {
    ImpactResult res{};
    const float energy_j = 0.5f * ammo.mass_kg * vel_mps * vel_mps;
    if (energy_j <= 1.0f) return res;

    // Hard stop: engine block / heavy armor plate
    if (mat == SurfaceMaterial::EngineBlock) {
        res.outcome = ImpactOutcome::Stopped;
        res.energy_lost_j = energy_j;
        return res;
    }

    // Effective thickness increases with obliquity (cos clamp avoids div-by-zero).
    const float rad = std::clamp(incidence_deg, 0.0f, 85.0f) * 0.0174532925f;
    const float eff_thick = std::max(0.001f, thickness_m) / std::max(0.15f, gridfall::detmath::cos(rad));

    float j_per_m = 0.0f;
    float deflect_base = 0.0f;
    switch (mat) {
    case SurfaceMaterial::Air:            j_per_m = 0.0f;       deflect_base = 0.0f; break;
    case SurfaceMaterial::Drywall:        j_per_m = 1800.0f;    deflect_base = 0.5f; break;
    case SurfaceMaterial::LaminatedGlass: j_per_m = 18000.0f;   deflect_base = 6.0f; break;
    case SurfaceMaterial::AutoSheetSteel: j_per_m = 190000.0f;  deflect_base = 4.5f; break;
    case SurfaceMaterial::Concrete:       j_per_m = 45000.0f;   deflect_base = 3.0f; break;
    case SurfaceMaterial::EngineBlock:    j_per_m = 1e9f;       deflect_base = 0.0f; break;
    }

    if (mat == SurfaceMaterial::LaminatedGlass && glass_opt != nullptr) {
        // Damaged laminated glass resists less on subsequent impacts.
        const float integrity = 1.0f - 0.55f * glass_opt->damage;
        j_per_m *= integrity;
        glass_opt->add_hit(energy_j);
        if (incidence_deg >= 58.0f && energy_j < j_per_m * eff_thick * 1.4f) {
            res.outcome = ImpactOutcome::Deflected;
            res.deflection_deg = deflect_base + (incidence_deg - 58.0f) * 0.35f;
            res.residual_vel_mps = vel_mps * 0.55f;
            res.energy_lost_j = energy_j * 0.6975f;
            return res;
        }
    }

    const float cost_j = j_per_m * eff_thick;
    if (energy_j > cost_j) {
        const float rem_j = energy_j - cost_j;
        res.outcome = ImpactOutcome::Penetrated;
        res.energy_lost_j = cost_j;
        res.residual_vel_mps = std::sqrt((2.0f * rem_j) / ammo.mass_kg);
        res.deflection_deg = deflect_base * (incidence_deg / 60.0f);
    } else {
        res.outcome = ImpactOutcome::Stopped;
        res.energy_lost_j = energy_j;
        res.residual_vel_mps = 0.0f;
    }
    return res;
}

} // namespace gridfall::ballistics_ng
