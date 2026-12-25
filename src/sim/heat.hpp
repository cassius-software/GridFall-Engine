// ===========================================================================
//  sim/heat.hpp - evidence-driven 6-tier escalation ladder
//
//  Replaces the M1 formula (STATUS.md §5: "kills/alarms/destroyed members only")
//  with the dossier §6.9 model: heat is *evidence*, each category decays
//  independently, and the ladder runs 0..6 where Tier 6 is the GRID ATU
//  anti-terrorism deployment.
//
//      0 GHOST                 local garrison only
//      1 LOCAL SECURITY        patrol re-tasked + light patrol dispatched
//      2 TACTICAL QRF          interceptor + 4-man breach team, flashbangs
//      3 HEAVY STRIKE FORCE    armored SUV roadblocks + vested riflemen
//      4 RECON ROTORCRAFT      searchlight + sniper
//      5 PMC SIEGE             20 mm APC + thermal hunters + smoke
//      6 BLACK-SITE KILL-SQUAD Venom kill-squad (0.45x) via gunship + bombardment
//  (six tiers kept from the beta, units from the Project Scorpion vision;
//   the waves themselves are spawned by sim/escalation.hpp + simulation.hpp)
//
//  Deterministic: integer tick cadence, dense arrays, no RNG, no wall clock.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cmath>
#include <array>

#include "../core/config.hpp"
#include "../core/simd_branchless.hpp"

namespace gridfall::heat {

enum class Evidence : uint8_t {
    Witness = 0,      // an NPC that saw Kira and survived
    Camera = 1,       // security footage not yet destroyed
    Kill = 2,         // a body the Grid can identify
    Destruction = 3,  // structural damage
    LoudWeapon = 4,   // unsuppressed gunfire
    Alarm = 5,        // a completed radio call
    Collateral = 6,   // civilian/environment damage
    Count = 7
};

inline constexpr const char* kEvidenceNames[7] = {
    "witness", "camera", "kill", "destruction", "loud_weapon", "alarm", "collateral"
};

inline constexpr const char* kTierNames[7] = {
    "GHOST", "LOCAL SECURITY", "TACTICAL QRF", "HEAVY STRIKE FORCE",
    "RECON ROTORCRAFT", "PMC SIEGE", "BLACK-SITE KILL-SQUAD"
};

struct HeatWeights {
    float weight[7] = {9, 7, 6, 8, 3, 25, 4};
    float decay_per_second = 0.9f;
    float threshold[6] = {12, 28, 44, 60, 76, 92};   // tiers 1..6
    uint32_t atu_squad_size = 3;

    static HeatWeights from_config(const core::Config& cfg) noexcept {
        HeatWeights w;
        w.weight[0] = cfg.f32("heat.witness_weight", 9.0f);
        w.weight[1] = cfg.f32("heat.camera_weight", 7.0f);
        w.weight[2] = cfg.f32("heat.kill_weight", 6.0f);
        w.weight[3] = cfg.f32("heat.destruction_weight", 8.0f);
        w.weight[4] = cfg.f32("heat.loud_weapon_weight", 3.0f);
        w.weight[5] = cfg.f32("heat.alarm_weight", 25.0f);
        w.weight[6] = cfg.f32("heat.collateral_weight", 4.0f);
        w.decay_per_second = cfg.f32("heat.decay_per_second", 0.9f);
        w.threshold[0] = cfg.f32("heat.tier1", 12.0f);
        w.threshold[1] = cfg.f32("heat.tier2", 28.0f);
        w.threshold[2] = cfg.f32("heat.tier3", 44.0f);
        w.threshold[3] = cfg.f32("heat.tier4", 60.0f);
        w.threshold[4] = cfg.f32("heat.tier5", 76.0f);
        w.threshold[5] = cfg.f32("heat.tier6", 92.0f);
        w.atu_squad_size = static_cast<uint32_t>(cfg.f32("heat.atu_squad_size", 3.0f));
        return w;
    }
};

class HeatLadder {
public:
    void init(const HeatWeights& w) noexcept {
        weights_ = w;
        evidence_.fill(0.0f);
        lifetime_.fill(0.0f);
        tier_ = 0;
        peak_tier_ = 0;
        atu_deployed_ = false;
        atu_pending_ = false;
        score_ = 0.0f;
    }

    void add(Evidence e, float amount = 1.0f) noexcept {
        const uint32_t i = static_cast<uint32_t>(e);
        if (i >= 7) return;
        evidence_[i] += amount;
        if (evidence_[i] > 40.0f) evidence_[i] = 40.0f;   // saturate a single category
        if (amount > 0.0f) lifetime_[i] += amount;          // never decays: the charge sheet
    }

    // Dev console / tests: pin the score to the bottom of `tier` (0..6) by
    // writing alarm evidence directly. Lifetime totals are not touched, so a
    // forced tier never shows up as a criminal charge.
    void force_tier(uint32_t tier) noexcept {
        evidence_.fill(0.0f);
        if (tier > 6) tier = 6;
        if (tier > 0) {
            const float target = weights_.threshold[tier - 1] + 2.0f;
            evidence_[5] = std::min(40.0f, target / std::max(0.01f, weights_.weight[5]));
        }
        tick();
    }

    // Called once per simulation tick (TG_SIM).
    void tick() noexcept {
        float total = 0.0f;
        for (uint32_t i = 0; i < 7; ++i) {
            evidence_[i] = std::max(0.0f, evidence_[i] - weights_.decay_per_second / 60.0f);
            total += evidence_[i] * weights_.weight[i];
        }
        score_ = math::branchless_clamp(total, 0.0f, 100.0f);

        uint32_t tier = 0;
        for (uint32_t t = 0; t < 6; ++t) {
            if (score_ >= weights_.threshold[t]) tier = t + 1;
        }
        tier_ = tier;
        if (tier_ > peak_tier_) peak_tier_ = tier_;
        if (tier_ >= 6 && !atu_deployed_) atu_pending_ = true;
    }

    // The simulation calls this once it has actually spawned the ATU squad.
    void mark_atu_deployed() noexcept {
        atu_deployed_ = true;
        atu_pending_ = false;
    }

    [[nodiscard]] float score() const noexcept { return score_; }
    [[nodiscard]] uint32_t tier() const noexcept { return tier_; }
    [[nodiscard]] uint32_t peak_tier() const noexcept { return peak_tier_; }
    [[nodiscard]] bool atu_pending() const noexcept { return atu_pending_; }
    [[nodiscard]] bool atu_deployed() const noexcept { return atu_deployed_; }
    [[nodiscard]] float evidence(Evidence e) const noexcept { return evidence_[static_cast<uint32_t>(e)]; }
    [[nodiscard]] float lifetime(Evidence e) const noexcept { return lifetime_[static_cast<uint32_t>(e)]; }
    [[nodiscard]] const std::array<float, 7>& evidence_all() const noexcept { return evidence_; }
    [[nodiscard]] const HeatWeights& weights() const noexcept { return weights_; }
    [[nodiscard]] const char* tier_name() const noexcept { return kTierNames[tier_ < 7 ? tier_ : 6]; }
    [[nodiscard]] bool is_six_star() const noexcept { return tier_ >= 6; }

    // Total destruction of camera evidence / hiding bodies lowers heat explicitly.
    void destroy_camera_evidence(float amount) noexcept { evidence_[1] = std::max(0.0f, evidence_[1] - amount); }
    void hide_body(float amount) noexcept { evidence_[2] = std::max(0.0f, evidence_[2] - amount); }

    [[nodiscard]] uint64_t state_hash() const noexcept {
        core::Hasher h;
        for (float v : evidence_) h.f32(v);
        for (float v : lifetime_) h.f32(v);
        h.f32(score_);
        h.u32(tier_);
        h.u32(peak_tier_);
        h.u32(atu_deployed_ ? 1u : 0u);
        return h.value();
    }

private:
    HeatWeights weights_{};
    std::array<float, 7> evidence_{};
    std::array<float, 7> lifetime_{};
    float score_ = 0.0f;
    uint32_t tier_ = 0;
    uint32_t peak_tier_ = 0;
    bool atu_deployed_ = false;
    bool atu_pending_ = false;
};

} // namespace gridfall::heat
