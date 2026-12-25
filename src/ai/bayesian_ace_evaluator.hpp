// ===========================================================================
//  ai/bayesian_ace_evaluator.hpp - Bayesian log-odds belief revision
//
//  The Grid's commanders and dispatch keep a belief about where Kira is, one
//  hypothesis per map cell, revised with the alpha-law update
//
//      log q_{t+1}(i) = alpha * [ log q_t(i) + log b_t(i) ] + c_t(i)
//
//  in log-odds space: q is the belief, b the evidence likelihood ratio, alpha
//  the contraction / trust exponent and c a bias term (environmental decay,
//  EMP noise). Evidence is weighted by tier (Julian's spec):
//
//      EMPIRICAL  0.95   line of sight, gunshot, CCTV, ballistic trace
//      PSEUDO     0.50   acoustic anomaly, a body / dead squadmate's silence
//      ANECDOTAL  0.10   civilian tip, relayed report, gang decoy
//
//  Two layers live here:
//    1. the kernel - BayesianBeliefChunkSoA (128 hypotheses, 64-byte aligned
//       SoA) and update_bayesian_belief_chunk(), exactly the law above;
//    2. BeliefGrid - up to 4096 cells (32 chunks) over a mission's bounds, fed
//       each tick from the AI's sensor channels (ai/agent_ai.hpp) and stepped
//       on the Grid's own clock (TG_WORLD: 0.20x while Kira is in Venom).
//
//  Determinism: the scalar, SSE2 and AVX2 kernels produce the SAME BITS. Each
//  uses one rounding per operation in the same order - (q + b), * alpha, + c -
//  never a fused multiply-add (FMA rounds once and would differ in the last
//  bit; the build passes -ffp-contract=off / MSVC /fp:strict, and the pragma
//  below keeps clang honest), and the clamp uses the SSE MAXPS/MINPS rule on
//  every path, so NaN clamps to the lower bound everywhere and signed zeros
//  agree. AVX2 is used only when the build targets it (-mavx2, /arch:AVX2);
//  the baseline x64 build (MSVC x64 included) runs the SSE2 kernel, wasm and
//  ARM the scalar one. tools/ci/check_belief.sh (gate 27) proves the three
//  agree bit for bit and pins the demo's belief trajectory.
//
//  The grid is observational: nothing in the simulation reads it back, so the
//  golden replay hash is unchanged. It has its own hash (belief_hash=).
// ===========================================================================
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../core/hash.hpp"
#include "../core/save_fields.hpp"
#include "../core/simd_branchless.hpp"

#if defined(__FAST_MATH__)
#error "bayesian_ace_evaluator.hpp needs IEEE float semantics: do not build the engine with -ffast-math"
#endif
#if defined(__clang__)
#pragma clang fp contract(off)
#endif

#if !defined(GRIDFALL_BELIEF_SCALAR) && defined(__AVX2__)
#  define GRIDFALL_BELIEF_AVX2 1
#  include <immintrin.h>
#else
#  define GRIDFALL_BELIEF_AVX2 0
#endif
#if !defined(GRIDFALL_BELIEF_SCALAR) && \
    (defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2))
#  define GRIDFALL_BELIEF_SSE2 1
#  include <emmintrin.h>
#else
#  define GRIDFALL_BELIEF_SSE2 0
#endif

namespace gridfall::ai {

// ============================================================================
//  EVIDENTIARY WEIGHT TIERS (alpha-law trust exponents)
// ============================================================================
namespace evidence_tier {
inline constexpr float ALPHA_EMPIRICAL = 0.95f;   // line of sight, CCTV IFF match, gunshot, ballistic trace
inline constexpr float ALPHA_PSEUDO    = 0.50f;   // acoustic anomaly, a squadmate's body / radio silence
inline constexpr float ALPHA_ANECDOTAL = 0.10f;   // unverified civilian tip or gang decoy
} // namespace evidence_tier

enum class EvidenceTier : uint8_t { None = 0, Anecdotal = 1, Pseudo = 2, Empirical = 3 };

[[nodiscard]] constexpr float tier_alpha(EvidenceTier t) noexcept {
    return t == EvidenceTier::Empirical ? evidence_tier::ALPHA_EMPIRICAL
         : t == EvidenceTier::Pseudo    ? evidence_tier::ALPHA_PSEUDO
         : t == EvidenceTier::Anecdotal ? evidence_tier::ALPHA_ANECDOTAL : 0.0f;
}

// Operational log-odds thresholds: ln(p / (1 - p)), as float literals.
inline constexpr float LOG_ODDS_PRIOR_NEUTRAL     =  0.0f;        // P = 0.50
inline constexpr float LOG_ODDS_SUSPICION_TRIGGER =  1.3862944f;  // P = 0.80  ln 4  - dispatch a patrol
inline constexpr float LOG_ODDS_ATU_6STAR_LOCK    =  2.9444390f;  // P = 0.95  ln 19 - GRID ATU lock
inline constexpr float LOG_ODDS_CLAMP_MIN         = -10.0f;       // keeps exp() of the belief finite
inline constexpr float LOG_ODDS_CLAMP_MAX         =  10.0f;
inline constexpr float LOG_LR_9_TO_1              =  2.1972246f;  // ln 9: "nine times likelier if she is there"
inline constexpr float LOG_LR_3_TO_1              =  1.0986123f;  // ln 3

// The clamp every kernel uses: max then min with the SSE operand rule
// (MAXPS/MINPS return the SECOND operand when either is NaN or both are zero),
// written so a compiler without SSE produces the same bits.
[[nodiscard]] inline float belief_clamp(float v) noexcept {
    const float m = v > LOG_ODDS_CLAMP_MIN ? v : LOG_ODDS_CLAMP_MIN;
    return m < LOG_ODDS_CLAMP_MAX ? m : LOG_ODDS_CLAMP_MAX;
}

// 128 hypotheses in five 64-byte aligned arrays (Structure of Arrays).
inline constexpr uint32_t kBeliefChunkCells = 128;
struct alignas(64) BayesianBeliefChunkSoA {
    alignas(64) float    log_odds_prior[kBeliefChunkCells];     // log q_t(i); the update writes log q_{t+1}(i) here
    alignas(64) float    log_likelihood_ev[kBeliefChunkCells];  // log b_t(i): this step's evidence
    alignas(64) float    alpha_trust_exp[kBeliefChunkCells];    // alpha(i)
    alignas(64) float    norm_bias_c[kBeliefChunkCells];        // c_t(i)
    alignas(64) uint32_t threshold_passed[kBeliefChunkCells];   // 0xFFFFFFFF where log q_{t+1}(i) >= LOG_ODDS_ATU_6STAR_LOCK
};
static_assert(alignof(BayesianBeliefChunkSoA) == 64, "belief chunks must sit on cache lines");
static_assert(sizeof(BayesianBeliefChunkSoA) == 5u * kBeliefChunkCells * 4u, "belief chunk must have no padding");
static_assert(kBeliefChunkCells % 8u == 0u, "the AVX2 kernel walks 8 hypotheses per step");

// Branchless scalar revision of one hypothesis.
[[nodiscard]] inline float update_bayesian_log_odds_scalar(float log_q_prior, float log_b_evidence, float alpha,
                                                           float c_decay = 0.0f) noexcept {
    const float sum  = log_q_prior + log_b_evidence;
    const float prod = alpha * sum;          // two roundings, never fused
    return belief_clamp(prod + c_decay);
}

[[nodiscard]] inline uint32_t belief_lock_mask(float log_q) noexcept {
    return math::mask_from_bool(log_q >= LOG_ODDS_ATU_6STAR_LOCK);
}

// Reference kernel: every SIMD path must reproduce these bits.
inline void update_bayesian_belief_chunk_scalar(BayesianBeliefChunkSoA& chunk) noexcept {
    for (uint32_t i = 0; i < kBeliefChunkCells; ++i) {
        const float post = update_bayesian_log_odds_scalar(chunk.log_odds_prior[i], chunk.log_likelihood_ev[i],
                                                           chunk.alpha_trust_exp[i], chunk.norm_bias_c[i]);
        chunk.log_odds_prior[i] = post;
        chunk.threshold_passed[i] = belief_lock_mask(post);
    }
}

#if GRIDFALL_BELIEF_SSE2
// SSE2: 4 hypotheses per step. Baseline on every x64 CPU and MSVC x64 build.
inline void update_bayesian_belief_chunk_sse2(BayesianBeliefChunkSoA& chunk) noexcept {
    const __m128 v_min = _mm_set1_ps(LOG_ODDS_CLAMP_MIN);
    const __m128 v_max = _mm_set1_ps(LOG_ODDS_CLAMP_MAX);
    const __m128 v_lock = _mm_set1_ps(LOG_ODDS_ATU_6STAR_LOCK);
    for (uint32_t i = 0; i < kBeliefChunkCells; i += 4) {
        const __m128 v_sum  = _mm_add_ps(_mm_load_ps(&chunk.log_odds_prior[i]), _mm_load_ps(&chunk.log_likelihood_ev[i]));
        const __m128 v_prod = _mm_mul_ps(_mm_load_ps(&chunk.alpha_trust_exp[i]), v_sum);
        __m128 v_post = _mm_add_ps(v_prod, _mm_load_ps(&chunk.norm_bias_c[i]));
        v_post = _mm_min_ps(_mm_max_ps(v_post, v_min), v_max);
        _mm_store_ps(&chunk.log_odds_prior[i], v_post);
        // ordered >= (false for NaN, which the clamp has already removed)
        _mm_store_si128(reinterpret_cast<__m128i*>(&chunk.threshold_passed[i]),
                        _mm_castps_si128(_mm_cmpge_ps(v_post, v_lock)));
    }
}
#endif

#if GRIDFALL_BELIEF_AVX2
// AVX2 build: 8 hypotheses per step. Multiply then add - not _mm256_fmadd_ps,
// whose single rounding would make AVX2 machines disagree with everyone else.
inline void update_bayesian_belief_chunk_avx2(BayesianBeliefChunkSoA& chunk) noexcept {
    const __m256 v_min = _mm256_set1_ps(LOG_ODDS_CLAMP_MIN);
    const __m256 v_max = _mm256_set1_ps(LOG_ODDS_CLAMP_MAX);
    const __m256 v_lock = _mm256_set1_ps(LOG_ODDS_ATU_6STAR_LOCK);
    for (uint32_t i = 0; i < kBeliefChunkCells; i += 8) {
        const __m256 v_sum  = _mm256_add_ps(_mm256_load_ps(&chunk.log_odds_prior[i]),
                                            _mm256_load_ps(&chunk.log_likelihood_ev[i]));
        const __m256 v_prod = _mm256_mul_ps(_mm256_load_ps(&chunk.alpha_trust_exp[i]), v_sum);
        __m256 v_post = _mm256_add_ps(v_prod, _mm256_load_ps(&chunk.norm_bias_c[i]));
        v_post = _mm256_min_ps(_mm256_max_ps(v_post, v_min), v_max);
        _mm256_store_ps(&chunk.log_odds_prior[i], v_post);
        _mm256_store_si256(reinterpret_cast<__m256i*>(&chunk.threshold_passed[i]),
                           _mm256_castps_si256(_mm256_cmp_ps(v_post, v_lock, _CMP_GE_OQ)));
    }
}
#endif

// The widest kernel this build has.
inline void update_bayesian_belief_chunk(BayesianBeliefChunkSoA& chunk) noexcept {
#if GRIDFALL_BELIEF_AVX2
    update_bayesian_belief_chunk_avx2(chunk);
#elif GRIDFALL_BELIEF_SSE2
    update_bayesian_belief_chunk_sse2(chunk);
#else
    update_bayesian_belief_chunk_scalar(chunk);
#endif
}

[[nodiscard]] constexpr const char* belief_kernel_name() noexcept {
    return GRIDFALL_BELIEF_AVX2 ? "AVX2" : (GRIDFALL_BELIEF_SSE2 ? "SSE2" : "scalar");
}

// Activation-steering hook for Diamond's gang diversions: belief in Kira's
// sector pushes C_RADIO_CALL up, anecdotal decoy noise elsewhere pulls it
// down. Gangs are not in the build yet, so nothing calls this per tick; it is
// pinned by the boot self-test and the unit suite.
[[nodiscard]] inline float compute_gang_diversion_steering_delta(float sector_log_odds,
                                                                 float rival_sector_anecdotal_noise) noexcept {
    const float pull = sector_log_odds * 0.25f;
    const float push = rival_sector_anecdotal_noise * evidence_tier::ALPHA_ANECDOTAL;
    const float raw = pull - push;
    const float lo = raw > -2.5f ? raw : -2.5f;
    return lo < 2.5f ? lo : 2.5f;
}

// ============================================================================
//  BeliefGrid - "where is Kira?" over a mission's floor plan
// ============================================================================
inline constexpr uint32_t kBeliefMaxChunks = 32;
inline constexpr uint32_t kBeliefMaxCells = kBeliefMaxChunks * kBeliefChunkCells;   // 4096
inline constexpr uint32_t kBeliefTop = 8;

struct BeliefTuning {
    float cell_m = 2.0f;                   // belief.cell_m (grows if the map needs more than 4096 cells)
    float idle_alpha = 0.99942f;           // belief.idle_alpha: per Grid tick, ~20 s half-life of an old lead
    float lr_sight = LOG_LR_9_TO_1;        // belief.lr_sight   (x sight confidence)       EMPIRICAL
    float lr_gunshot = LOG_LR_9_TO_1;      // belief.lr_gunshot (unsuppressed shot heard)  EMPIRICAL
    float lr_noise = LOG_LR_3_TO_1;        // belief.lr_noise   (x loudness heard)         PSEUDO
    float lr_body = LOG_LR_3_TO_1;         // belief.lr_body    (a body found)             PSEUDO
    float lr_report = LOG_LR_9_TO_1;       // belief.lr_report  (relayed witness report)   ANECDOTAL
    float lr_clear = -0.4054651f;          // belief.lr_clear   ln(2/3): a guard on the spot sees nothing  EMPIRICAL
};

struct BeliefCell {
    float x = 0.0f, z = 0.0f;              // cell centre (m)
    float log_odds = 0.0f;
};

struct BeliefSummary {
    uint32_t updates = 0;                  // Grid ticks the belief has been revised
    uint32_t cells = 0;
    uint32_t suspect = 0;                  // cells >= LOG_ODDS_SUSPICION_TRIGGER
    uint32_t locked = 0;                   // cells >= LOG_ODDS_ATU_6STAR_LOCK
    float    kira = 0.0f;                  // belief in the cell Kira is standing in
    uint32_t top_count = 0;
    BeliefCell top[kBeliefTop]{};          // strongest positive leads, best first
};

class BeliefGrid {
public:
    // Lays a grid over [min_x, max_x] x [min_z, max_z]; every hypothesis starts
    // neutral (log-odds 0, P = 0.5).
    void init(float min_x, float max_x, float min_z, float max_z, const BeliefTuning& t) noexcept {
        tune_ = t;
        if (!(tune_.cell_m > 0.05f)) tune_.cell_m = 2.0f;
        // forgetting must stay a contraction: 0.5 halves a lead every Grid tick, 1.0 never forgets
        if (!(tune_.idle_alpha >= 0.5f)) tune_.idle_alpha = 0.5f;
        if (tune_.idle_alpha > 1.0f) tune_.idle_alpha = 1.0f;
        const float w = max_x > min_x ? max_x - min_x : 1.0f;
        const float d = max_z > min_z ? max_z - min_z : 1.0f;
        float cell = tune_.cell_m;
        uint32_t cols = 1, rows = 1;
        for (int guard = 0; guard < 64; ++guard) {
            cols = static_cast<uint32_t>(w / cell) + 1u;
            rows = static_cast<uint32_t>(d / cell) + 1u;
            if (cols * rows <= kBeliefMaxCells) break;
            cell *= 1.25f;
        }
        x0_ = min_x; z0_ = min_z; cell_m_ = cell; inv_cell_ = 1.0f / cell;
        cols_ = cols; rows_ = rows; cells_ = cols * rows;
        chunks_ = (cells_ + kBeliefChunkCells - 1u) / kBeliefChunkCells;
        chunk_.assign(chunks_, BayesianBeliefChunkSoA{});
        acc_.assign(cells_, 0.0f);
        for (BayesianBeliefChunkSoA& c : chunk_) {
            for (uint32_t i = 0; i < kBeliefChunkCells; ++i) c.alpha_trust_exp[i] = tune_.idle_alpha;
        }
        updates_ = 0;
        pending_ = 0;
    }

    [[nodiscard]] bool ready() const noexcept { return cells_ != 0; }
    [[nodiscard]] uint32_t cells() const noexcept { return cells_; }
    [[nodiscard]] uint32_t cols() const noexcept { return cols_; }
    [[nodiscard]] uint32_t rows() const noexcept { return rows_; }
    [[nodiscard]] float cell_m() const noexcept { return cell_m_; }
    [[nodiscard]] const BeliefTuning& tuning() const noexcept { return tune_; }

    // Cell index of a world position (clamped onto the grid).
    [[nodiscard]] uint32_t cell_of(float x, float z) const noexcept {
        float fx = (x - x0_) * inv_cell_, fz = (z - z0_) * inv_cell_;
        fx = fx > 0.0f ? fx : 0.0f;                            // NaN lands on the edge, never out of range
        fz = fz > 0.0f ? fz : 0.0f;
        uint32_t cx = fx < static_cast<float>(cols_) ? static_cast<uint32_t>(fx) : cols_ - 1u;
        uint32_t cz = fz < static_cast<float>(rows_) ? static_cast<uint32_t>(fz) : rows_ - 1u;
        if (cx >= cols_) cx = cols_ - 1u;
        if (cz >= rows_) cz = rows_ - 1u;
        return cz * cols_ + cx;
    }
    [[nodiscard]] BeliefCell cell(uint32_t i) const noexcept {
        BeliefCell c{};
        if (i >= cells_) return c;
        c.x = x0_ + (static_cast<float>(i % cols_) + 0.5f) * cell_m_;
        c.z = z0_ + (static_cast<float>(i / cols_) + 0.5f) * cell_m_;
        c.log_odds = chunk_[i / kBeliefChunkCells].log_odds_prior[i % kBeliefChunkCells];
        return c;
    }
    [[nodiscard]] float log_odds(uint32_t i) const noexcept {
        return i < cells_ ? chunk_[i / kBeliefChunkCells].log_odds_prior[i % kBeliefChunkCells] : 0.0f;
    }
    [[nodiscard]] float log_odds_at(float x, float z) const noexcept { return ready() ? log_odds(cell_of(x, z)) : 0.0f; }

    // One piece of evidence about the cell at (x, z): log_lr is the natural log
    // of the likelihood ratio (ln 9 = "nine times likelier if she is there",
    // negative = evidence she is not), weight scales it by how much of a Grid
    // tick the observer's time group covered (0.20 in Venom). The tier's trust
    // exponent weights the evidence; it is folded in when the step runs.
    void observe(float x, float z, float log_lr, EvidenceTier tier, float weight = 1.0f) noexcept {
        if (!ready() || tier == EvidenceTier::None) return;
        const float v = tier_alpha(tier) * (log_lr * weight);
        if (!(v == v)) return;                                 // NaN evidence is no evidence
        const uint32_t i = cell_of(x, z);
        acc_[i] += v;
        ++pending_;
    }

    // Revises every hypothesis once per whole Grid tick that elapsed. The
    // evidence gathered since the last revision goes into the first one.
    //
    // Mapping onto the alpha law: alpha(i) is the slow forgetting rate
    // (belief.idle_alpha) for every cell and the tier trust weights the
    // evidence itself, b(i) = sum(alpha_tier * ln LR) / idle_alpha, so
    //     q' = idle_alpha * q + sum(alpha_tier * ln LR).
    // Applying the tier's alpha to the PRIOR as well would let one anecdotal
    // tip that AGREES with a confirmed sighting cut the belief by 90 %.
    void step(uint32_t grid_ticks) noexcept {
        if (!ready() || grid_ticks == 0) return;
        const float inv_idle = 1.0f / tune_.idle_alpha;
        for (uint32_t k = 0; k < grid_ticks; ++k) {
            for (uint32_t ch = 0; ch < chunks_; ++ch) {
                BayesianBeliefChunkSoA& c = chunk_[ch];
                const uint32_t base = ch * kBeliefChunkCells;
                for (uint32_t i = 0; i < kBeliefChunkCells; ++i) {
                    const uint32_t cell_index = base + i;
                    const bool live = cell_index < cells_ && k == 0;
                    c.log_likelihood_ev[i] = live ? acc_[cell_index] * inv_idle : 0.0f;
                    c.norm_bias_c[i] = 0.0f;
                }
                update_bayesian_belief_chunk(c);
            }
            ++updates_;
        }
        std::fill(acc_.begin(), acc_.end(), 0.0f);
        pending_ = 0;
    }

    [[nodiscard]] BeliefSummary summary(float kira_x, float kira_z) const noexcept {
        BeliefSummary s{};
        s.updates = updates_;
        s.cells = cells_;
        if (!ready()) return s;
        s.kira = log_odds_at(kira_x, kira_z);
        for (uint32_t i = 0; i < cells_; ++i) {
            const float q = log_odds(i);
            s.suspect += q >= LOG_ODDS_SUSPICION_TRIGGER ? 1u : 0u;
            s.locked += chunk_[i / kBeliefChunkCells].threshold_passed[i % kBeliefChunkCells] ? 1u : 0u;
            if (!(q > 0.0f)) continue;
            // insertion into the top list; ties keep the lower cell index first
            uint32_t at = s.top_count;
            while (at > 0 && s.top[at - 1].log_odds < q) --at;
            if (at >= kBeliefTop) continue;
            const uint32_t last = s.top_count < kBeliefTop ? s.top_count : kBeliefTop - 1u;
            for (uint32_t j = last; j > at; --j) s.top[j] = s.top[j - 1];
            s.top[at] = cell(i);
            if (s.top_count < kBeliefTop) ++s.top_count;
        }
        return s;
    }

    // Belief trajectory hash (gate 27). Covers every hypothesis and the lock masks.
    [[nodiscard]] uint64_t hash() const noexcept {
        core::Hasher h;
        h.u32(cells_);
        h.u32(updates_);
        for (uint32_t i = 0; i < cells_; ++i) {
            h.f32(log_odds(i));
            h.u32(chunk_[i / kBeliefChunkCells].threshold_passed[i % kBeliefChunkCells]);
        }
        return h.value();
    }

private:
    BeliefTuning tune_{};
    float    x0_ = 0.0f, z0_ = 0.0f, cell_m_ = 2.0f, inv_cell_ = 0.5f;
    uint32_t cols_ = 0, rows_ = 0, cells_ = 0, chunks_ = 0;
    uint32_t updates_ = 0, pending_ = 0;          // revisions so far; observations waiting for the next one
    std::vector<BayesianBeliefChunkSoA> chunk_;   // hypotheses (log q) + lock masks
    std::vector<float>    acc_;                   // evidence since the last revision, tier-weighted
    GF_SAVE_FIELDS(tune_, x0_, z0_, cell_m_, inv_cell_, cols_, rows_, cells_, chunks_, updates_, pending_,
                   chunk_, acc_)
};

} // namespace gridfall::ai
