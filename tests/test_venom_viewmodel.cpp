#include "catch_amalgamated.hpp"

#include "audio/acoustics_dsp_96k.hpp"
#include "core/nextgen_gameplay_modes.hpp"
#include "render/fp_viewmodel_rig.hpp"

#include <cmath>

using namespace gridfall;

TEST_CASE("venom_overdrive: 0.20x/0.65x ramp, momentum boosts, slam-back & 1 HP dry comedown", "[venom][gate1]") {
    modes::VenomOverdriveState st{};
    modes::VenomOverdriveOutput out{};

    for (int i = 0; i < 30; ++i) {
        out = st.step(true, modes::MoveAction::Dive, 1.0f / 60.0f, 1);
    }
    CHECK(out.world_scale == Catch::Approx(0.20f).margin(0.01f));
    CHECK(out.player_scale == Catch::Approx(0.65f).margin(0.01f));
    CHECK(out.debris_scale < 0.15f);
    CHECK(out.momentum_boost > 1.40f);
    CHECK(out.ev100_punch > 0.80f);
    CHECK(out.chromatic_aberr > 0.60f);
    CHECK_FALSE(out.comedown_active);

    // Exit triggers slam-back pulse and harsh 1 HP dry comedown
    const auto ex = st.step(false, modes::MoveAction::Normal, 1.0f / 60.0f, 1);
    CHECK(ex.slam_exit_pulse);
    CHECK(ex.comedown_active);
    CHECK(ex.comedown_hp_floor == Catch::Approx(1.0f));
    CHECK(ex.desaturation > 0.50f);

    // After comedown drains, returns to clean normal
    for (int i = 0; i < 200; ++i) {
        out = st.step(false, modes::MoveAction::Normal, 1.0f / 60.0f, 1);
    }
    CHECK_FALSE(out.comedown_active);
    CHECK(out.world_scale == Catch::Approx(1.0f).margin(1e-4f));
    CHECK(out.desaturation == Catch::Approx(0.0f).margin(1e-4f));
}

TEST_CASE("audio_96k: violent gunshot layers, Venom dilation stretch, heartbeat & slam-back", "[venom][audio96k]") {
    const auto rt   = audio_96k::make_violent_gunshot_96k(false, 1.0f, 1.0f, false);
    const auto slow = audio_96k::make_violent_gunshot_96k(false, 1.0f, 0.20f, true);

    CHECK(rt.sub_punch_body > 1.25f);
    CHECK(rt.close_muzzle_crack > 1.25f);
    CHECK(slow.tail_decay_s > rt.tail_decay_s * 2.5f);
    CHECK(slow.pitch_scale < 0.65f);
    CHECK(slow.brass_ping_gain > rt.brass_ping_gain);
    CHECK(slow.ear_pressure_dip_db <= -16.0f);
    CHECK(slow.ambiance_duck_gain < rt.ambiance_duck_gain);

    const auto bus_slow = audio_96k::VenomAudioBusState::compute(0.20f, false);
    const auto bus_exit = audio_96k::VenomAudioBusState::compute(1.0f, true);
    CHECK(bus_slow.heartbeat_hz < 45.0f);
    CHECK(bus_slow.heartbeat_gain > 0.85f);
    CHECK(bus_exit.master_slam_boost > 1.40f);
}

TEST_CASE("viewmodel: articulated 2039 meshes have finite normals and zero degenerate triangles", "[venom][viewmodel]") {
    std::array<viewmodel::RigVertex, viewmodel::kMaxViewmodelVerts> verts{};
    viewmodel::PoseOutput pose{};
    pose.bolt_kick_m = 0.03f;
    pose.mag_drop_m  = 0.05f;

    const size_t n_carbine = viewmodel::build_weapon_mesh(viewmodel::WeaponModelKind::Carbine2039, true, pose, verts);
    CHECK(n_carbine >= 36 * 10);
    CHECK(n_carbine % 3 == 0);

    for (size_t i = 0; i < n_carbine; i += 3) {
        const auto& a = verts[i];
        const auto& b = verts[i + 1];
        const auto& c = verts[i + 2];
        CHECK(std::isfinite(a.nx));
        CHECK(std::isfinite(a.ny));
        CHECK(std::isfinite(a.nz));
        const float ux = b.px - a.px, uy = b.py - a.py, uz = b.pz - a.pz;
        const float vx = c.px - a.px, vy = c.py - a.py, vz = c.pz - a.pz;
        const float cx = uy * vz - uz * vy;
        const float cy = uz * vx - ux * vz;
        const float cz = ux * vy - uy * vx;
        const float area2 = cx * cx + cy * cy + cz * cz;
        CHECK(area2 > 1e-12f); // no degenerate zero-area triangles
    }

    const size_t n_pistol = viewmodel::build_weapon_mesh(viewmodel::WeaponModelKind::Sidearm2039, true, pose, verts);
    CHECK(n_pistol >= 36 * 4);
}

TEST_CASE("viewmodel: damped-spring recoil, dry reload & 2-bone IK converge cleanly", "[venom][viewmodel]") {
    viewmodel::FpViewmodelRig rig{};
    viewmodel::PoseInput in{};
    in.fire_pulse = true;
    in.ads_01 = 1.0f;
    in.venom_01 = 1.0f;
    const auto shot = rig.step(in);
    CHECK(shot.bolt_kick_m > 0.0f);
    CHECK(std::isfinite(shot.pitch_rad));

    in.fire_pulse = false;
    viewmodel::PoseOutput settled{};
    for (int i = 0; i < 120; ++i) settled = rig.step(in);
    CHECK(std::fabs(settled.bolt_kick_m) < 0.002f);

    in.reload_01 = 0.80f;
    in.dry_reload = true;
    const auto dr = rig.step(in);
    CHECK(dr.bolt_kick_m > 0.01f);

    const auto ik = viewmodel::solve_2bone_ik(0.30f, -0.15f, 0.28f, 0.26f);
    CHECK(ik.valid);
    CHECK(std::isfinite(ik.elbow_x));
    CHECK(std::isfinite(ik.elbow_y));
}
