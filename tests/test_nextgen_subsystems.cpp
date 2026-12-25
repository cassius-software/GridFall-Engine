#include "catch_amalgamated.hpp"

#include "ai/mechinterp_concepts.hpp"
#include "audio/acoustics_dsp_96k.hpp"
#include "core/nextgen_gameplay_modes.hpp"
#include "physics/ballistics_nextgen.hpp"

#include <chrono>
#include <cstdio>

using namespace gridfall;

TEST_CASE("ballistics_ng: G1/G7 drag, barrel scaling, transonic peak, 10k-step determinism", "[nextgen_sub][ballistics]") {
    ballistics_ng::AmmoSpec rifle{};
    rifle.drag_model = ballistics_ng::DragModel::G7;
    rifle.bc = 0.243f;
    rifle.mass_kg = 0.0040f;
    rifle.muzzle_vel_mps = 910.0f;
    rifle.ref_barrel_in = 14.5f;

    CHECK(ballistics_ng::scale_muzzle_velocity(rifle, 10.5f) < rifle.muzzle_vel_mps);
    CHECK(ballistics_ng::scale_muzzle_velocity(rifle, 20.0f) > rifle.muzzle_vel_mps);
    CHECK(ballistics_ng::transonic_instability(1.02f) > ballistics_ng::transonic_instability(2.0f));
    CHECK(ballistics_ng::drag_coeff(ballistics_ng::DragModel::G1, 1.2f) >
          ballistics_ng::drag_coeff(ballistics_ng::DragModel::G7, 1.2f));
    CHECK(ballistics_ng::emits_supersonic_crack(rifle, 910.0f));

    ballistics_ng::AmmoSpec sub = rifle;
    sub.subsonic = true;
    CHECK_FALSE(ballistics_ng::emits_supersonic_crack(sub, 300.0f));

    // 10,000-step deterministic drag & windshield stress test
    float v1 = rifle.muzzle_vel_mps;
    float v2 = rifle.muzzle_vel_mps;
    for (int i = 0; i < 10000; ++i) {
        v1 = ballistics_ng::step_velocity_drag(rifle, v1, 1.0f / 600.0f, 1.0f);
        v2 = ballistics_ng::step_velocity_drag(rifle, v2, 1.0f / 600.0f, 1.0f);
    }
    CHECK(v1 == v2);
    CHECK(v1 > 0.0f);
    CHECK(v1 < rifle.muzzle_vel_mps);
}

TEST_CASE("ballistics_ng: cover vs concealment, windshield spiderweb/deflection, malfunctions", "[nextgen_sub][ballistics]") {
    ballistics_ng::AmmoSpec rifle{};
    rifle.mass_kg = 0.0040f;
    rifle.muzzle_vel_mps = 910.0f;

    // Drywall is concealment: rifle penetrates
    const auto dw = ballistics_ng::resolve_terminal_impact(rifle, 910.0f, ballistics_ng::SurfaceMaterial::Drywall, 0.02f, 0.0f);
    CHECK(dw.outcome == ballistics_ng::ImpactOutcome::Penetrated);
    CHECK(dw.residual_vel_mps > 700.0f);

    // Engine block is hard stop
    const auto eb = ballistics_ng::resolve_terminal_impact(rifle, 910.0f, ballistics_ng::SurfaceMaterial::EngineBlock, 0.2f, 0.0f);
    CHECK(eb.outcome == ballistics_ng::ImpactOutcome::Stopped);

    // Windshield progressive spider-web + deflection at steep angle
    ballistics_ng::WindshieldState glass{};
    const auto hit1 = ballistics_ng::resolve_terminal_impact(rifle, 910.0f, ballistics_ng::SurfaceMaterial::LaminatedGlass, 0.008f, 65.0f, &glass);
    CHECK(glass.spiderweb_stage() >= 1);
    CHECK((hit1.outcome == ballistics_ng::ImpactOutcome::Deflected || hit1.outcome == ballistics_ng::ImpactOutcome::Penetrated));
    for (int i = 0; i < 6; ++i) {
        (void)ballistics_ng::resolve_terminal_impact(rifle, 910.0f, ballistics_ng::SurfaceMaterial::LaminatedGlass, 0.008f, 10.0f, &glass);
    }
    CHECK(glass.spiderweb_stage() == 3);

    // Suppressor heat/fouling malfunction + clear drills
    ballistics_ng::SuppressorState sup{true, 1.25f, -0.5f, 22.0f};
    ballistics_ng::FirearmThermalState th{};
    for (int i = 0; i < 120; ++i) th.add_shot(sup);
    CHECK(th.barrel_temp_c > 350.0f);
    th.shots_fired = 2; // forces DoubleFeed bucket
    REQUIRE(th.evaluate_malfunction(0.0f) == ballistics_ng::Malfunction::DoubleFeed);
    CHECK_FALSE(th.clear_drill(false)); // tap-rack does NOT clear double feed
    CHECK(th.clear_drill(true));        // full strip-rack clears it
    CHECK(th.malfunction == ballistics_ng::Malfunction::None);
}

TEST_CASE("mechinterp: 40-NPC Top-k sparse steering, AR top-3, FSM & <500us benchmark", "[nextgen_sub][mechinterp]") {
    mechinterp::ConceptBatch batch;
    batch.clear(40);

    batch.set_concept(0, mechinterp::ConceptId::DistractionCuriosity, 0.55f);
    batch.inject_steering(1, mechinterp::SteeringVector::execution_panic());
    batch.inject_steering(2, mechinterp::SteeringVector::taunt_ego_tilt());
    batch.inject_steering(3, mechinterp::SteeringVector::shredded_cover());

    batch.step_all();
    CHECK(batch.fsm[0] == mechinterp::NpcFsmState::Investigating);
    CHECK(batch.fsm[1] == mechinterp::NpcFsmState::Panicked);
    CHECK(batch.fsm[2] == mechinterp::NpcFsmState::Combat);
    CHECK(batch.fsm[3] == mechinterp::NpcFsmState::Panicked);
    CHECK(batch.top3[1].entries[0].id == mechinterp::ConceptId::AllyDownPanic);

    // Measure 40-NPC tick latency (avg over 2000 iterations)
    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kIters = 2000;
    for (int i = 0; i < kIters; ++i) {
        batch.step_all();
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double avg_us = std::chrono::duration<double, std::micro>(t1 - t0).count() / kIters;
    std::printf("[BENCH] mechinterp 40-NPC Top-k step_all: %.3f us/tick (budget < 500.0 us)\n", avg_us);
    CHECK(avg_us < 500.0);
}

TEST_CASE("audio_96k: 4-layer mix, N-wave crack, cabin dip, Doppler, multi-listener", "[nextgen_sub][audio96k]") {
    const auto loud = audio_96k::make_gunshot_layers(false, 1.0f);
    const auto sup  = audio_96k::make_gunshot_layers(true, 1.0f);
    CHECK(loud.close_muzzle_crack > sup.close_muzzle_crack);
    CHECK(sup.bolt_action_clack > loud.bolt_action_clack);

    float miss = 0.0f;
    CHECK(audio_96k::check_nwave_crack(0.0f, 0.0f, 1.0f, 0.0f, 20.0f, 1.2f, 900.0f, 343.0f, 2.5f, miss));
    CHECK(miss == Catch::Approx(1.2f).margin(1e-4f));
    CHECK_FALSE(audio_96k::check_nwave_crack(0.0f, 0.0f, 1.0f, 0.0f, 20.0f, 1.2f, 300.0f, 343.0f, 2.5f, miss));

    const auto cabin = audio_96k::VehicleCabinAcoustics::compute(true, 1.0f);
    CHECK(cabin.ear_pressure_dip_db < -10.0f);
    CHECK(audio_96k::pre_detonation_sub_gain(40) < 0.2f);
    CHECK(audio_96k::drone_doppler_pitch(400.0f, 25.0f) > 400.0f);

    std::array<audio_96k::ListenerPose, 4> ls{};
    ls[0] = {0.0f, 0.0f, 0.0f, true, false};
    ls[1] = {40.0f, 0.0f, 0.0f, true, true};
    const auto rt = audio_96k::route_multi_listener(ls, 2.0f, 0.0f, 0.0f, 2.0f, true);
    CHECK(rt.primary_listener == 0);
    CHECK(rt.other_duck_gain < 0.5f);
}

TEST_CASE("modes: Scorpion Venom 1P vs co-op, 3-tier AR eye glow, compliance filter", "[nextgen_sub][modes]") {
    const auto solo = modes::resolve_venom_mode(true, 1);
    CHECK(solo.mode == modes::VenomMode::SoloTimeDilation);
    CHECK(solo.world_num == 1);
    CHECK(solo.world_den == 5);
    CHECK(solo.player_num == 13);
    CHECK(solo.player_den == 20);

    const auto coop = modes::resolve_venom_mode(true, 4, false);
    CHECK(coop.mode == modes::VenomMode::CoopReflexBoost);
    CHECK(coop.world_num == 1);
    CHECK(coop.world_den == 1);

    const auto pulse = modes::resolve_venom_mode(true, 2, true);
    CHECK(pulse.mode == modes::VenomMode::SharedBriefPulse);

    CHECK(modes::resolve_eye_glow(false, false).tier == modes::ArEyeGlowTier::Idle);
    CHECK(modes::resolve_eye_glow(true, false).tier == modes::ArEyeGlowTier::ActiveMenu);
    CHECK(modes::resolve_eye_glow(false, true).tier == modes::ArEyeGlowTier::VenomNvg);

    modes::ComplianceFilterState cf{true, true, modes::RedactionVisual::Monochrome, true};
    CHECK(cf.should_apply(true, true));
    CHECK_FALSE(cf.should_apply(false, true)); // strictly first-person
    CHECK_FALSE(cf.should_apply(true, false)); // impact frame only
}
