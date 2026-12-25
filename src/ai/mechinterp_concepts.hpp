#pragma once
// ---------------------------------------------------------------------------
//  Real-Time Mechanistic Interpretability Concept Engine (SoA, Zero-Alloc)
// ---------------------------------------------------------------------------
//  Cache-aligned (alignas(32)) SoA buffers for up to 40 active NPCs.
//  Branchless Top-k sparse feature masking over the 9 canonical latent
//  concepts, calibrated linear activation steering vectors, diegetic AR
//  top-3 telemetry readout, and deterministic 5-state FSM coupling.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <array>
#include <cstdint>

namespace gridfall::mechinterp {

inline constexpr uint32_t kMaxNpcs     = 40;
inline constexpr uint32_t kNumConcepts = 9;
inline constexpr uint32_t kTopK        = 3;

enum class ConceptId : uint8_t {
    FlankExposure         = 0,
    AllyDownPanic         = 1,
    SuppressionPressure   = 2,
    DistractionCuriosity  = 3,
    EgoTilt               = 4,
    CoverCompromised      = 5,
    CivilianInterference  = 6,
    DroneSupport          = 7,
    WeaponDryVulnerability = 8,
};

enum class NpcFsmState : uint8_t {
    Routine       = 0,
    Suspicious    = 1,
    Investigating = 2,
    Combat        = 3,
    Panicked      = 4,
};

struct SteeringVector {
    std::array<float, kNumConcepts> delta{};

    static constexpr SteeringVector execution_panic() noexcept {
        SteeringVector v{};
        v.delta[static_cast<size_t>(ConceptId::AllyDownPanic)] = 0.85f;
        v.delta[static_cast<size_t>(ConceptId::EgoTilt)] = 0.35f;
        return v;
    }
    static constexpr SteeringVector taunt_ego_tilt() noexcept {
        SteeringVector v{};
        v.delta[static_cast<size_t>(ConceptId::EgoTilt)] = 0.90f;
        v.delta[static_cast<size_t>(ConceptId::FlankExposure)] = 0.25f;
        return v;
    }
    static constexpr SteeringVector shredded_cover() noexcept {
        SteeringVector v{};
        v.delta[static_cast<size_t>(ConceptId::CoverCompromised)] = 0.95f;
        v.delta[static_cast<size_t>(ConceptId::SuppressionPressure)] = 0.45f;
        return v;
    }
};

struct TelemetryEntry {
    ConceptId id    = ConceptId::FlankExposure;
    float     value = 0.0f;
};

struct TelemetryTop3 {
    std::array<TelemetryEntry, kTopK> entries{};
};

// Cache-aligned SoA container for 40 NPCs x 9 concepts.
struct ConceptBatch {
    alignas(32) std::array<std::array<float, kMaxNpcs>, kNumConcepts> raw{};
    alignas(32) std::array<std::array<float, kMaxNpcs>, kNumConcepts> sparse{};
    alignas(32) std::array<NpcFsmState, kMaxNpcs> fsm{};
    alignas(32) std::array<TelemetryTop3, kMaxNpcs> top3{};
    uint32_t active_count = 0;

    void clear(uint32_t count) noexcept {
        active_count = std::min(count, kMaxNpcs);
        for (uint32_t c = 0; c < kNumConcepts; ++c) {
            raw[c].fill(0.0f);
            sparse[c].fill(0.0f);
        }
        fsm.fill(NpcFsmState::Routine);
        top3.fill(TelemetryTop3{});
    }

    void set_concept(uint32_t npc, ConceptId id, float val) noexcept {
        if (npc >= active_count) return;
        raw[static_cast<size_t>(id)][npc] = std::max(0.0f, val);
    }

    void inject_steering(uint32_t npc, const SteeringVector& vec, float gain = 1.0f) noexcept {
        if (npc >= active_count) return;
        for (uint32_t c = 0; c < kNumConcepts; ++c) {
            raw[c][npc] = std::clamp(raw[c][npc] + vec.delta[c] * gain, 0.0f, 1.5f);
        }
    }

    // Runs Top-k sparse gating, extracts diegetic AR Top-3, and updates 5-state FSM.
    void step_all(float decay = 0.96f) noexcept {
        for (uint32_t i = 0; i < active_count; ++i) {
            // Find Top-3 indices deterministically (tie-break by lower ConceptId).
            std::array<float, kNumConcepts> vals{};
            for (uint32_t c = 0; c < kNumConcepts; ++c) {
                vals[c] = raw[c][i];
                sparse[c][i] = 0.0f;
            }
            TelemetryTop3 t3{};
            for (uint32_t k = 0; k < kTopK; ++k) {
                uint32_t best_c = 0;
                float best_v = -1.0f;
                for (uint32_t c = 0; c < kNumConcepts; ++c) {
                    if (vals[c] > best_v) {
                        best_v = vals[c];
                        best_c = c;
                    }
                }
                const float keep = (best_v > 0.0f) ? best_v : 0.0f;
                t3.entries[k] = {static_cast<ConceptId>(best_c), keep};
                sparse[best_c][i] = keep;
                vals[best_c] = -2.0f;
            }
            top3[i] = t3;

            const float panic = sparse[static_cast<size_t>(ConceptId::AllyDownPanic)][i];
            const float suppr = sparse[static_cast<size_t>(ConceptId::SuppressionPressure)][i];
            const float cover = sparse[static_cast<size_t>(ConceptId::CoverCompromised)][i];
            const float curio = sparse[static_cast<size_t>(ConceptId::DistractionCuriosity)][i];
            const float ego   = sparse[static_cast<size_t>(ConceptId::EgoTilt)][i];
            const float max_v = t3.entries[0].value;

            if (panic >= 0.70f || (cover >= 0.80f && suppr >= 0.40f)) {
                fsm[i] = NpcFsmState::Panicked;
            } else if (suppr >= 0.35f || ego >= 0.60f || cover >= 0.50f) {
                fsm[i] = NpcFsmState::Combat;
            } else if (curio >= 0.40f) {
                fsm[i] = NpcFsmState::Investigating;
            } else if (max_v >= 0.18f) {
                fsm[i] = NpcFsmState::Suspicious;
            } else {
                fsm[i] = NpcFsmState::Routine;
            }

            // Decay raw activations for next tick (deterministic float mul).
            for (uint32_t c = 0; c < kNumConcepts; ++c) {
                raw[c][i] *= decay;
            }
        }
    }
};

} // namespace gridfall::mechinterp
