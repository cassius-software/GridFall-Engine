// ===========================================================================
//  ai/concept_brain.hpp - mechanistic-interpretability tactical AI
//
//  16 normalised sensor channels are projected onto 16 monosemantic tactical
//  concepts (a sparse, ReLU-gated latent dictionary). The arg-max concept
//  selects the agent's behaviour branch, so guard decisions are *inspectable*
//  and *steerable* rather than hidden in a behaviour-tree black box:
//
//      z = ReLU( ((W_enc . x) + b + steer_add) * steer_mul )
//      action = argmax(z)
//
//  Activation steering (steer_add / steer_mul) is the gameplay hook: an EMP
//  jammer clamps C_RADIO_CALL to zero, intimidation spikes C_TERROR, a squad
//  wipe spikes C_REGROUP. Weights are data (content/data/ai_concepts.weights).
//
//  Determinism note: the reduction is a strictly ordered scalar sum so the
//  result is bit-identical across machines and compilers. `GRIDFALL_SIMD_STRICT`
//  (off by default) enables an explicit AVX2 FMA path, which is faster but may
//  differ in the last mantissa bit between CPU generations.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>

#include "../core/simd_branchless.hpp"

#if defined(__AVX2__) && !defined(GRIDFALL_SIMD_STRICT)
#  define GRIDFALL_BRAIN_AVX2 1
#  include <immintrin.h>
#else
#  define GRIDFALL_BRAIN_AVX2 0
#endif

namespace gridfall::ai {

inline constexpr uint32_t kConceptCount = 16;
inline constexpr uint32_t kSensorCount  = 16;

// Monosemantic tactical concepts (indices are stable: they are serialised in
// traces, tuned in the editor, and referenced by steering gadgets).
enum ConceptId : uint32_t {
    C_PATROL          = 0,
    C_INVESTIGATE     = 1,
    C_DISGUISE_CHECK  = 2,
    C_RADIO_CALL      = 3,
    C_SUPPRESS        = 4,
    C_FLANK_LEFT      = 5,
    C_FLANK_RIGHT     = 6,
    C_BREACH_COVER    = 7,
    C_COVER_DIVE      = 8,
    C_VENOM_POP       = 9,
    C_TERROR_FLINCH   = 10,
    C_ANTI_ARMOR      = 11,
    C_SEARCH          = 12,
    C_EVADE           = 13,
    C_REGROUP         = 14,
    C_WITNESS_REPORT  = 15
};

// Sensor channel indices.
enum SensorId : uint32_t {
    S_SIGHT_CONF      = 0,
    S_DISTANCE        = 1,
    S_LIGHT           = 2,
    S_PLAYER_SPEED    = 3,
    S_PLAYER_CROUCH   = 4,
    S_IS_RADIO_OP     = 5,
    S_SQUAD_CASUALTY  = 6,
    S_SQUAD_SIZE      = 7,
    S_VENOM_ACTIVE    = 8,
    S_HEAT            = 9,
    S_SELF_HP         = 10,
    S_ALARM           = 11,
    S_LAST_KNOWN_AGE  = 12,
    S_NOISE           = 13,
    S_DISGUISE_MISS   = 14,
    S_IS_ATU          = 15
};

inline constexpr const char* kConceptNames[kConceptCount] = {
    "PATROL", "INVESTIGATE", "DISGUISE_CHECK", "RADIO_CALL", "SUPPRESS", "FLANK_L", "FLANK_R", "BREACH_COVER",
    "COVER_DIVE", "VENOM_POP", "TERROR_FLINCH", "ANTI_ARMOR", "SEARCH", "EVADE", "REGROUP", "WITNESS_REPORT"
};

struct ConceptBrain {
    // Learned/designed encoder weights: [concept][sensor]
    alignas(64) float w[kConceptCount][kSensorCount]{};
    alignas(64) float b[kConceptCount]{};

    // Activation steering (per-agent gameplay interventions)
    alignas(64) float steer_add[kConceptCount]{};
    alignas(64) float steer_mul[kConceptCount]{};

    ConceptBrain() { set_identity_steering(); }

    void set_identity_steering() noexcept {
        for (uint32_t i = 0; i < kConceptCount; ++i) {
            steer_add[i] = 0.0f;
            steer_mul[i] = 1.0f;
        }
    }

    // Loads a plain-text weight file:
    //   line 1: "GRIDFALL_CONCEPTS 16 16"
    //   then 16 rows of 16 floats          (encoder)
    //   then 1 row of 16 floats            (bias)
    //   lines starting with '#' are comments
    bool load(const char* path) {
        std::FILE* f = std::fopen(path, "rb");   // binary: text mode rewrites CRLF on Windows
        if (!f) return false;
        char line[512];
        int idx = 0;
        while (std::fgets(line, sizeof line, f)) {
            if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
            if (line[0] == 'G') continue;
            float vals[kSensorCount];
            const int n = std::sscanf(line, "%f %f %f %f %f %f %f %f %f %f %f %f %f %f %f %f",
                                      &vals[0], &vals[1], &vals[2], &vals[3], &vals[4], &vals[5], &vals[6], &vals[7],
                                      &vals[8], &vals[9], &vals[10], &vals[11], &vals[12], &vals[13], &vals[14], &vals[15]);
            if (n != static_cast<int>(kSensorCount)) { std::fclose(f); return false; }
            if (idx < static_cast<int>(kConceptCount)) {
                for (uint32_t s = 0; s < kSensorCount; ++s) w[idx][s] = vals[s];
            } else if (idx == static_cast<int>(kConceptCount)) {
                for (uint32_t s = 0; s < kSensorCount; ++s) b[s] = vals[s];
            } else {
                break;
            }
            ++idx;
        }
        std::fclose(f);
        loaded_ = (idx > static_cast<int>(kConceptCount));
        return loaded_;
    }

    // Raw encoder output z = W.x + b, *before* any steering. Exposed so the
    // editor and the replay viewer can re-apply steering interactively and get
    // exactly the same answer the simulation would.
    void logits(const float sensors[kSensorCount], float out[kConceptCount]) const noexcept {
        for (uint32_t c = 0; c < kConceptCount; ++c) {
            float acc = 0.0f;
            for (uint32_t s = 0; s < kSensorCount; ++s) acc += sensors[s] * w[c][s];
            out[c] = acc + b[c];
        }
    }

    // Full pass with per-agent steering layered on top of the brain-wide
    // steering: z' = (z + steer_global + steer_agent_add) * steer_global_mul * steer_agent_mul
    uint32_t evaluate_steered(const float z[kConceptCount], const float* agent_add, const float* agent_mul,
                              float out[kConceptCount]) const noexcept {
        uint32_t best_idx = C_PATROL;
        float best_val = -1.0f;
        for (uint32_t c = 0; c < kConceptCount; ++c) {
            float acc = z[c];
            if (agent_add) acc += agent_add[c];
            acc = (acc + steer_add[c]) * steer_mul[c];
            if (agent_mul) acc *= agent_mul[c];
            const float act = acc > 0.0f ? acc : 0.0f;
            out[c] = act;
            const uint32_t gt = math::mask_from_bool(act > best_val);
            best_val = math::branchless_select_f32(gt, act, best_val);
            best_idx = math::branchless_select_u32(gt, c, best_idx);
        }
        return best_idx;
    }

    // Returns the winning concept; writes all activations into out[16].
    uint32_t evaluate(const float sensors[kSensorCount], float out[kConceptCount]) const noexcept {
        uint32_t best_idx = C_PATROL;
        float best_val = -1.0f;
        for (uint32_t c = 0; c < kConceptCount; ++c) {
            float acc = 0.0f;
            for (uint32_t s = 0; s < kSensorCount; ++s) acc += sensors[s] * w[c][s];   // ordered: bit-exact
            acc += b[c];
            acc = (acc + steer_add[c]) * steer_mul[c];
            const float act = acc > 0.0f ? acc : 0.0f;      // ReLU
            out[c] = act;
            const uint32_t gt = math::mask_from_bool(act > best_val);
            best_val = math::branchless_select_f32(gt, act, best_val);
            best_idx = math::branchless_select_u32(gt, c, best_idx);
        }
        return best_idx;
    }

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }

private:
    bool loaded_ = false;
};

} // namespace gridfall::ai
