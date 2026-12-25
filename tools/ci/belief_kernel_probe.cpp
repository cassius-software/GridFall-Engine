// ===========================================================================
//  tools/ci/belief_kernel_probe.cpp - gate 27: one belief kernel, one answer
//
//  Feeds 2 000 chunks (256 000 hypotheses) of awkward inputs - ordinary
//  log-odds, the clamp and lock edges, signed zeros, subnormals, +-inf, NaN,
//  huge magnitudes - through the widest kernel this build has and through the
//  scalar reference, requires the two to agree bit for bit, and prints one
//  FNV-1a digest of every output. tools/ci/check_belief.sh builds this with
//  AVX2, SSE2-only, scalar-only, clang, 32-bit SSE2, Windows (under Wine) and
//  wasm32: every build must print the same digest.
//
//  It then runs one scripted BeliefGrid scenario (an 80 x 60 m map, 900 Grid
//  ticks of sightings, gunshots, noise, bodies, "clear" sweeps and decoy tips,
//  some at NaN / infinite / off-map positions, skipped and doubled ticks) and
//  prints the grid's belief hash. viewer/shared/gridfall_belief.js runs the
//  same script in JavaScript (tools/ci/check_belief_js.js) and must print the
//  same hash: the studio's live guards revise belief with the engine's maths.
//
//  Exit 0 = the kernel agrees with the scalar reference; 1 = it does not.
// ===========================================================================
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>

#include "ai/bayesian_ace_evaluator.hpp"

namespace {

uint64_t g_state = 0x9E3779B97F4A7C15ull;
uint32_t next_u32() {
    // xorshift64*: deterministic on every platform
    g_state ^= g_state >> 12; g_state ^= g_state << 25; g_state ^= g_state >> 27;
    return static_cast<uint32_t>((g_state * 0x2545F4914F6CDD1Dull) >> 32);
}
float bits(uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; }

float awkward() {
    static const uint32_t special[] = {
        0x00000000u, 0x80000000u,                      // +0, -0
        0x7F800000u, 0xFF800000u,                      // +inf, -inf
        0x7FC00000u, 0xFFC00001u, 0x7F800001u,         // quiet NaNs, a signalling NaN pattern
        0x00000001u, 0x807FFFFFu,                      // subnormals
        0x41200000u, 0xC1200000u,                      // +-10 (the clamp)
        0x403C7192u, 0x403C7191u, 0x403C7193u,         // ln 19 and its neighbours (the lock)
        0x3FB17218u,                                   // ln 4 (the patrol trigger)
        0x7F7FFFFFu, 0xFF7FFFFFu,                      // +-FLT_MAX
    };
    const uint32_t r = next_u32();
    switch (r & 7u) {
        case 0: return bits(special[(r >> 3) % (sizeof special / sizeof special[0])]);
        case 1: return bits(next_u32());                                   // any bit pattern
        default: {
            // ordinary log-odds in about [-24, 24]
            const float u = static_cast<float>(next_u32() >> 8) * (1.0f / 16777216.0f);
            return (u - 0.5f) * 48.0f;
        }
    }
}

float awkward_alpha() {
    const uint32_t r = next_u32() & 7u;
    if (r == 0) return gridfall::ai::evidence_tier::ALPHA_EMPIRICAL;
    if (r == 1) return gridfall::ai::evidence_tier::ALPHA_PSEUDO;
    if (r == 2) return gridfall::ai::evidence_tier::ALPHA_ANECDOTAL;
    if (r == 3) return 0.99942f;
    return awkward();
}

// The scripted grid scenario. Mirrored statement for statement by
// GFBelief.scenarioHash() in viewer/shared/gridfall_belief.js.
uint64_t grid_scenario(uint32_t& out_locked, uint32_t& out_suspect, uint32_t& out_updates) {
    using namespace gridfall::ai;
    g_state = 0xD1B54A32D192ED03ull;
    BeliefGrid g;
    g.init(-40.0f, 40.0f, -30.0f, 30.0f, BeliefTuning{});
    const BeliefTuning& t = g.tuning();
    float kx = 6.0f, kz = -4.0f;                                // where "Kira" is
    for (uint32_t tick = 0; tick < 900; ++tick) {
        const uint32_t r = next_u32();
        // Kira drifts; the evidence mostly lands near her, sometimes not at all
        kx += (static_cast<float>(r & 15u) - 7.5f) * 0.05f;
        kz += (static_cast<float>((r >> 4) & 15u) - 7.5f) * 0.05f;
        const uint32_t n = (r >> 8) & 3u;
        for (uint32_t e = 0; e < n; ++e) {
            const uint32_t q = next_u32();
            float x = kx + (static_cast<float>(q & 255u) - 127.5f) * 0.04f;
            float z = kz + (static_cast<float>((q >> 8) & 255u) - 127.5f) * 0.04f;
            if ((q >> 16) % 61u == 0u) x = bits(0x7FC00000u);                  // NaN position
            if ((q >> 16) % 67u == 0u) z = bits(0xFF800000u);                  // -inf
            if ((q >> 16) % 71u == 0u) x = 1.0e6f;                            // far off the map
            const float conf = static_cast<float>((q >> 22) & 63u) * (1.0f / 63.0f);
            const float weight = ((q >> 28) & 1u) ? 1.0f : 0.2f;              // Venom slows the Grid's clock
            switch ((q >> 29) & 7u) {
                case 0: g.observe(x, z, t.lr_sight * conf, EvidenceTier::Empirical, weight); break;
                case 1: g.observe(x, z, t.lr_gunshot, EvidenceTier::Empirical, weight); break;
                case 2: g.observe(x, z, t.lr_noise * conf, EvidenceTier::Pseudo, weight); break;
                case 3: g.observe(x, z, t.lr_body, EvidenceTier::Pseudo, weight); break;
                case 4: g.observe(-x, -z, t.lr_report, EvidenceTier::Anecdotal, weight); break;   // a decoy tip
                case 5: g.observe(x + 9.0f, z, t.lr_clear, EvidenceTier::Empirical, weight); break;
                case 6: g.observe(x, z, bits(0x7FC00000u), EvidenceTier::Empirical, weight); break; // NaN evidence
                default: g.observe(x, z, t.lr_sight, EvidenceTier::None, weight); break;          // no tier
            }
        }
        const uint32_t steps = ((r >> 10) % 13u == 0u) ? 0u : (((r >> 10) % 17u == 0u) ? 2u : 1u);
        g.step(steps);
    }
    const BeliefSummary s = g.summary(kx, kz);
    out_locked = s.locked; out_suspect = s.suspect; out_updates = s.updates;
    return g.hash();
}

} // namespace

int main() {
    using namespace gridfall::ai;
    auto a = std::make_unique<BayesianBeliefChunkSoA>();
    auto b = std::make_unique<BayesianBeliefChunkSoA>();
    uint64_t digest = 0xcbf29ce484222325ull;
    uint32_t mismatched = 0, locked = 0;
    for (uint32_t round = 0; round < 2000; ++round) {
        for (uint32_t i = 0; i < kBeliefChunkCells; ++i) {
            a->log_odds_prior[i] = awkward();
            a->log_likelihood_ev[i] = awkward();
            a->alpha_trust_exp[i] = awkward_alpha();
            a->norm_bias_c[i] = (next_u32() & 3u) ? 0.0f : awkward();
            a->threshold_passed[i] = next_u32();          // must be overwritten
        }
        std::memcpy(b.get(), a.get(), sizeof *a);
        update_bayesian_belief_chunk(*a);
        update_bayesian_belief_chunk_scalar(*b);
        if (std::memcmp(a.get(), b.get(), sizeof *a) != 0) {
            if (mismatched < 5) {
                for (uint32_t i = 0; i < kBeliefChunkCells; ++i) {
                    uint32_t x, y;
                    std::memcpy(&x, &a->log_odds_prior[i], 4);
                    std::memcpy(&y, &b->log_odds_prior[i], 4);
                    if (x != y || a->threshold_passed[i] != b->threshold_passed[i]) {
                        std::printf("MISMATCH round %u cell %u: %s %08x/%08x vs scalar %08x/%08x\n", round, i,
                                    belief_kernel_name(), x, a->threshold_passed[i], y, b->threshold_passed[i]);
                        break;
                    }
                }
            }
            ++mismatched;
        }
        for (uint32_t i = 0; i < kBeliefChunkCells; ++i) {
            uint32_t x;
            std::memcpy(&x, &b->log_odds_prior[i], 4);
            const uint32_t words[2] = {x, b->threshold_passed[i]};
            const auto* p = reinterpret_cast<const uint8_t*>(words);
            for (int k = 0; k < 8; ++k) { digest ^= p[k]; digest *= 0x100000001b3ull; }
            locked += b->threshold_passed[i] ? 1u : 0u;
        }
    }
    uint32_t gl = 0, gs = 0, gu = 0;
    const uint64_t gh = grid_scenario(gl, gs, gu);
    std::printf("belief grid scenario: %u revisions, %u locked, %u suspect, hash=%016llx\n", gu, gl, gs,
                static_cast<unsigned long long>(gh));
    std::printf("belief kernel %s: 256000 hypotheses, %u locked, digest=%016llx, %s\n", belief_kernel_name(), locked,
                static_cast<unsigned long long>(digest),
                mismatched == 0 ? "identical to the scalar reference" : "DIFFERS from the scalar reference");
    return mismatched == 0 ? 0 : 1;
}
