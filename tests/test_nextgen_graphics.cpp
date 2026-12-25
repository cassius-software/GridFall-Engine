#include "catch_amalgamated.hpp"

#include "render/graphics_settings.hpp"
#include "render/pipeline_graph.hpp"
#include "render/rhi_backend_caps.hpp"

using namespace gridfall::render;

TEST_CASE("nextgen: ABI layout and trivial copyability invariants", "[nextgen][render]") {
    static_assert(sizeof(RhiBackendCaps) == 32);
    static_assert(sizeof(GraphicsSettings) == 64);
    CHECK(alignof(RhiBackendCaps) == 16);
    CHECK(alignof(GraphicsSettings) == 16);
}

TEST_CASE("nextgen: tier auto-selection across mobile, laptop, Apple Silicon, PS6-class", "[nextgen][render]") {
    CHECK(select_max_supported_tier(RhiBackendCaps::make_mobile_tbdr(2048)) == QualityTier::Tier0_MobileLow);
    CHECK(select_max_supported_tier(RhiBackendCaps::make_non_rt_laptop(4096)) == QualityTier::Tier2_High);
    CHECK(select_max_supported_tier(RhiBackendCaps::make_apple_silicon(true, 8192)) == QualityTier::Tier3_Ultra);
    CHECK(select_max_supported_tier(RhiBackendCaps::make_apple_silicon(false, 8192)) == QualityTier::Tier1_Medium);
    CHECK(select_max_supported_tier(RhiBackendCaps::make_nextgen_tier4(16384)) == QualityTier::Tier4_NextGen);
}

TEST_CASE("nextgen: Tier 4 settings downgrade gracefully on mobile TBDR and non-RT laptop", "[nextgen][render]") {
    const auto mobile = RhiBackendCaps::make_mobile_tbdr(2048);
    GraphicsSettings sm = make_preset(QualityTier::Tier4_NextGen);
    const uint32_t dm = validate_against_caps(sm, mobile);
    CHECK(dm >= 6);
    CHECK(sm.geometry == GeometryMode::InstancedPVS);
    CHECK(sm.global_illumination == GiMode::IBL_Only);
    CHECK(sm.reflections == ReflectionMode::IBL_EnvOnly);
    CHECK(sm.neural_denoiser == 0);
    CHECK(sm.hdr_enabled == 0);
    CHECK(sm.texture_budget_mb <= 1536u);

    const auto laptop = RhiBackendCaps::make_non_rt_laptop(4096);
    GraphicsSettings sl = make_preset(QualityTier::Tier4_NextGen);
    const uint32_t dl = validate_against_caps(sl, laptop);
    CHECK(dl >= 4);
    CHECK(sl.geometry == GeometryMode::IndirectHiZ);
    CHECK(sl.global_illumination == GiMode::DDGI_Probes);
    CHECK(sl.texture_budget_mb <= 3072u);

    const auto tier4 = RhiBackendCaps::make_nextgen_tier4(24576);
    GraphicsSettings s4 = make_preset(QualityTier::Tier4_NextGen);
    CHECK(validate_against_caps(s4, tier4) == 0);
}

TEST_CASE("nextgen: GraphicsSettings deterministic binary round-trip", "[nextgen][render]") {
    const GraphicsSettings in = make_preset(QualityTier::Tier3_Ultra);
    std::array<uint8_t, sizeof(GraphicsSettings)> buf{};
    serialize_settings(in, buf);
    GraphicsSettings out{};
    REQUIRE(deserialize_settings(buf, out));
    CHECK(out.preset == in.preset);
    CHECK(out.shadows == in.shadows);
    CHECK(out.global_illumination == in.global_illumination);
    CHECK(out.texture_budget_mb == in.texture_budget_mb);
    CHECK(out.target_ev100 == Catch::Approx(in.target_ev100));

    // Reject unknown version
    buf[0] = 99;
    CHECK_FALSE(deserialize_settings(buf, out));
}

TEST_CASE("nextgen: canonical render-pass DAG topo-sorts cleanly and computes lifetimes", "[nextgen][render]") {
    const auto graph = build_canonical_nextgen_graph();
    std::array<uint16_t, 16> order{};
    size_t len = 0;
    std::array<ResourceLifetime, static_cast<size_t>(ResourceId::Count)> lifetimes{};
    REQUIRE(graph.compile(order, len, lifetimes));
    CHECK(len == graph.pass_count());
    CHECK(lifetimes[static_cast<size_t>(ResourceId::Backbuffer)].used);
    CHECK(lifetimes[static_cast<size_t>(ResourceId::GBuffer)].first_pass <
          lifetimes[static_cast<size_t>(ResourceId::GBuffer)].last_pass);
}

TEST_CASE("nextgen: render-pass DAG rejects dependency cycles", "[nextgen][render]") {
    PipelineGraph<8> bad;
    bad.add_pass({"PassA", PassQueue::Graphics, res_bit(ResourceId::GBuffer), res_bit(ResourceId::HdrColor), 1});
    bad.add_pass({"PassB", PassQueue::Graphics, res_bit(ResourceId::HdrColor), res_bit(ResourceId::GBuffer), 1});
    std::array<uint16_t, 8> order{};
    size_t len = 0;
    std::array<ResourceLifetime, static_cast<size_t>(ResourceId::Count)> lifetimes{};
    CHECK_FALSE(bad.compile(order, len, lifetimes));
}
