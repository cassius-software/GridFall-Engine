// ===========================================================================
//  tests/test_ws6_audio.cpp - WS-6 gate 25 (C++ half): acoustic raycasting,
//  LFE routing and hitstop ducking.
//
//    [acoustics]  every case in this file (gate 25 runs the tag; the WebAudio
//                 half is tools/ci/check_audio.js)
//
//  Pure-module cases build a GeometryWorld by hand and check the numbers the
//  header promises (inverse distance, per-material transmission, the quarter-
//  decibel LFE rule, portal diffraction, Sabine RT60). Simulation cases check
//  that the cues the sim emits carry those numbers, that a lethal execution or
//  a structural failure ducks the ambient bus by -24 dB for exactly 120 ms
//  before its transient, and that audio never touches the state hash.
// ===========================================================================
#include <catch_amalgamated.hpp>

#include <cmath>
#include <map>
#include <memory>
#include <vector>

#include "audio/acoustics.hpp"
#include "core/config.hpp"
#include "core/detmath.hpp"
#include "destruction/structural_graph.hpp"
#include "sim/simulation.hpp"
#include "campaign_scripts.hpp"

using namespace gridfall;
using math::Vec3;
using ballistics::WeaponId;
using audio::Sound;

namespace {

constexpr const char* kCfg     = "content/data/gameplay.cfg";
constexpr const char* kMission = "content/missions/bin/m1_rainline_infiltration.gmb";

std::unique_ptr<sim::Simulation> make_sim(uint16_t mask = 0, const char* path = kMission) {
    core::Config cfg;
    REQUIRE(cfg.load(kCfg));
    auto s = std::make_unique<sim::Simulation>();
    s->set_winters_files(mask);
    REQUIRE(s->init(cfg, path));
    s->set_trace_enabled(false);
    return s;
}

float db(float lin) { return 20.0f * std::log10(lin); }
float yaw_to(Vec3 from, Vec3 to) { return detmath::atan2(to.x - from.x, to.z - from.z); }

// A 40 m bedrock slab to stand on, nothing else.
world::GeometryWorld open_ground() {
    world::GeometryWorld g;
    g.add_box({-40, -1, -40}, {40, 0, 40}, world::Material::Bedrock, world::flags::Solid);
    return g;
}

const audio::Cue* find_cue(const std::vector<audio::Cue>& v, Sound k) {
    for (const audio::Cue& c : v) if (c.kind == k) return &c;
    return nullptr;
}

void park_others(sim::Simulation& s, std::initializer_list<uint32_t> keep) {
    const uint32_t n = s.agent_count();
    for (uint32_t i = 0; i < n; ++i) {
        bool kept = false;
        for (uint32_t k : keep) kept |= (k == i);
        if (kept) continue;
        s.teleport_agent(s.agent_entity(i), {22.5f, 0.0f, 14.5f - static_cast<float>(i) * 0.6f, 0.0f});
    }
}

} // namespace

// ---------------------------------------------------------------------------
//  Pure module
// ---------------------------------------------------------------------------
TEST_CASE("acoustics: material + duck constants are the decibels they claim; every LFE sits in 40-60 Hz", "[acoustics]") {
    for (const audio::MaterialAcoustics& m : audio::kMaterials) {
        CHECK(m.trans == Catch::Approx(std::pow(10.0, -m.loss_db / 20.0)).epsilon(1e-6));
        CHECK(m.trans_lf == Catch::Approx(std::pow(10.0, -m.loss_db / 80.0)).epsilon(1e-6));
        CHECK(m.cutoff_hz < audio::kClearHz);
        CHECK(m.absorption > 0.0f);
        CHECK(m.absorption < 1.0f);
    }
    // heavier walls take more: glass < drywall < steel < concrete < bedrock
    const auto& M = audio::kMaterials;
    CHECK(M[0].loss_db < M[1].loss_db);
    CHECK(M[1].loss_db < M[3].loss_db);
    CHECK(M[3].loss_db < M[2].loss_db);
    CHECK(M[2].loss_db < M[4].loss_db);
    CHECK(db(audio::kDuckGain) == Catch::Approx(-24.0f).margin(1e-4));
    CHECK(audio::kDuckHoldSub == 7200u);                    // 120 ms of 1/60,000 s
    CHECK(audio::kDiffraction == Catch::Approx(std::pow(10.0, -3.0 / 20.0)).epsilon(1e-6));
    for (uint32_t k = 1; k < static_cast<uint32_t>(Sound::Count); ++k) {
        const audio::SoundSpec& sp = audio::spec(static_cast<Sound>(k));
        INFO("sound " << k);
        if (sp.lfe > 0.0f) {
            CHECK(sp.lfe_hz >= 40.0f);
            CHECK(sp.lfe_hz <= 60.0f);
        }
    }
    // the spec's LFE sources: gunshots, collapses, the Venom heartbeat (+ blasts, executions)
    for (Sound s : {Sound::Gunshot, Sound::Shotgun, Sound::Explosion, Sound::Collapse, Sound::Execution, Sound::Heartbeat})
        CHECK(audio::spec(s).lfe >= 0.75f);
    CHECK(audio::spec(Sound::Suppressed).lfe < 0.2f * audio::spec(Sound::Gunshot).lfe);
    CHECK(audio::spec(Sound::Snap).lfe == 0.0f);
    // only lethal executions and structural failures duck
    for (uint32_t k = 1; k < static_cast<uint32_t>(Sound::Count); ++k) {
        const Sound s = static_cast<Sound>(k);
        CHECK((audio::spec(s).ducks != 0) == (s == Sound::Execution || s == Sound::Collapse));
    }
}

TEST_CASE("acoustics: a clear line is inverse distance with no low-pass", "[acoustics]") {
    world::GeometryWorld g = open_ground();
    audio::Acoustics a;
    a.build(g);
    const Vec3 src{0.0f, 1.5f, 0.0f, 0.0f}, lis{10.0f, 1.5f, 0.0f, 0.0f};
    const audio::Result r = a.evaluate(g, src, lis, Sound::Gunshot);
    CHECK(r.path == 0);
    CHECK(r.walls == 0);
    CHECK(r.distance == Catch::Approx(10.0f));
    CHECK(r.direct_gain == Catch::Approx(0.85f / 10.0f));
    CHECK(r.occluded_lowpass_hz == audio::kClearHz);
    CHECK(r.lfe_sub_gain == Catch::Approx(0.80f * 2.0f / 10.0f));
    CHECK(r.lfe_hz == 50.0f);
    // doubling the distance is -6 dB
    const audio::Result r2 = a.evaluate(g, src, {20.0f, 1.5f, 0.0f, 0.0f}, Sound::Gunshot);
    CHECK(db(r2.direct_gain / r.direct_gain) == Catch::Approx(-6.0206f).margin(1e-3));
    // inside the 1 m reference the gain saturates at the source level
    CHECK(a.evaluate(g, src, {0.5f, 1.5f, 0.0f, 0.0f}, Sound::Shotgun).direct_gain == Catch::Approx(1.0f));
}

TEST_CASE("acoustics: walls attenuate by material and compound; the sub band loses a quarter of the decibels", "[acoustics]") {
    const Vec3 src{0.0f, 1.5f, 0.0f, 0.0f}, lis{10.0f, 1.5f, 0.0f, 0.0f};
    using world::Material;
    using namespace world::flags;

    world::GeometryWorld g = open_ground();
    const uint32_t concrete = g.add_box({4.8f, 0.0f, -5.0f}, {5.2f, 3.0f, 5.0f}, Material::Concrete, Solid);
    audio::Acoustics a;
    a.build(g);
    const audio::Result clear = audio::Acoustics{}.evaluate(open_ground(), src, lis, Sound::Gunshot);
    audio::Result r = a.evaluate(g, src, lis, Sound::Gunshot);
    CHECK(r.path == 1);
    CHECK(r.walls == 1);
    CHECK(db(r.direct_gain / clear.direct_gain) == Catch::Approx(-30.0f).margin(1e-3));
    CHECK(r.occluded_lowpass_hz == 500.0f);
    CHECK(db(r.lfe_sub_gain / clear.lfe_sub_gain) == Catch::Approx(-7.5f).margin(1e-3));

    // drywall is lighter
    world::GeometryWorld gd = open_ground();
    gd.add_box({4.8f, 0.0f, -5.0f}, {5.2f, 3.0f, 5.0f}, Material::Drywall, Solid);
    const audio::Result rd = audio::Acoustics{}.evaluate(gd, src, lis, Sound::Gunshot);
    CHECK(db(rd.direct_gain / clear.direct_gain) == Catch::Approx(-12.0f).margin(1e-3));
    CHECK(rd.occluded_lowpass_hz == 2000.0f);

    // a second wall (drywall) compounds: -42 dB, cutoff = min x 0.7
    g.add_box({7.0f, 0.0f, -5.0f}, {7.1f, 3.0f, 5.0f}, Material::Drywall, Solid);
    r = a.evaluate(g, src, lis, Sound::Gunshot);
    CHECK(r.walls == 2);
    CHECK(db(r.direct_gain / clear.direct_gain) == Catch::Approx(-42.0f).margin(1e-3));
    CHECK(r.occluded_lowpass_hz == Catch::Approx(500.0f * 0.7f));

    // 3D: a beam overhead (y 3..4) does not occlude a line at 1.5 m
    world::GeometryWorld gb = open_ground();
    gb.add_box({4.8f, 3.0f, -5.0f}, {5.2f, 4.0f, 5.0f}, Material::Steel, Solid);
    CHECK(audio::Acoustics{}.evaluate(gb, src, lis, Sound::Gunshot).walls == 0);
    // an inactive box is a hole
    g.set_active(concrete, false);
    CHECK(a.evaluate(g, src, lis, Sound::Gunshot).walls == 1);
    // and order of the boxes does not change the result (combined by id)
    world::GeometryWorld g1 = open_ground(), g2 = open_ground();
    g1.add_box({4.8f, 0.0f, -5.0f}, {5.2f, 3.0f, 5.0f}, Material::Glass, Solid);
    g1.add_box({7.0f, 0.0f, -5.0f}, {7.1f, 3.0f, 5.0f}, Material::Steel, Solid);
    g2.add_box({7.0f, 0.0f, -5.0f}, {7.1f, 3.0f, 5.0f}, Material::Steel, Solid);
    g2.add_box({4.8f, 0.0f, -5.0f}, {5.2f, 3.0f, 5.0f}, Material::Glass, Solid);
    const audio::Result o1 = audio::Acoustics{}.evaluate(g1, src, lis, Sound::Explosion);
    const audio::Result o2 = audio::Acoustics{}.evaluate(g2, src, lis, Sound::Explosion);
    CHECK(o1.direct_gain == Catch::Approx(o2.direct_gain).epsilon(1e-6));
    CHECK(o1.occluded_lowpass_hz == o2.occluded_lowpass_hz);
}

TEST_CASE("acoustics: a destroyed structural member opens a portal and the sound bends through it", "[acoustics]") {
    using world::Material;
    using namespace world::flags;
    world::GeometryWorld g = open_ground();
    g.add_box({4.8f, 0.0f, -6.0f}, {5.2f, 3.0f, 2.0f}, Material::Concrete, Solid);
    g.add_box({4.8f, 0.0f, 4.0f}, {5.2f, 3.0f, 6.0f}, Material::Concrete, Solid);
    const uint32_t panel = g.add_box({4.8f, 0.0f, 2.0f}, {5.2f, 3.0f, 4.0f}, Material::Concrete,
                                     Solid | Destructible | Structural);
    destruction::StructuralGraph graph;
    const uint32_t member = graph.add_member(g, panel, 500.0f, 0);
    audio::Acoustics a;
    a.build(g);
    const Vec3 src{0.0f, 1.5f, 0.0f, 0.0f}, lis{10.0f, 1.5f, 0.0f, 0.0f};

    const audio::Result before = a.evaluate(g, src, lis, Sound::Gunshot);
    CHECK(before.path == 1);
    CHECK(before.portal_box == world::kNoBox);

    std::vector<destruction::DestructEvent> ev;
    REQUIRE(graph.apply_energy(g, member, 600.0f, ev));
    bool portal_event = false;
    for (const auto& e : ev) {
        if (e.kind != destruction::EventKind::AcousticPortalOpen) continue;
        portal_event = true;
        a.add_portal(e.box);
    }
    CHECK(portal_event);

    const audio::Result after = a.evaluate(g, src, lis, Sound::Gunshot);
    CHECK(after.path == 2);
    CHECK(after.portal_box == panel);
    CHECK(after.walls == 1);                                // the straight line still hits the wall
    // aperture = the opening's point nearest the midpoint, inset 0.3 m from
    // its jambs: (5, 1.5, 2.3)
    const float d = std::sqrt(25.0f + 2.3f * 2.3f);
    const float bend = 0.5f + 0.5f * ((25.0f - 2.3f * 2.3f) / (25.0f + 2.3f * 2.3f));
    const float expect = 0.85f / (2.0f * d) * audio::kDiffraction * (0.5f + 0.5f * bend);
    CHECK(after.direct_gain == Catch::Approx(expect).epsilon(1e-4));
    CHECK(after.direct_gain > 10.0f * before.direct_gain);   // far louder than through 30 dB of concrete
    CHECK(after.occluded_lowpass_hz == Catch::Approx(audio::kClearHz * (0.15f + 0.85f * bend)).epsilon(1e-4));
    CHECK(after.occluded_lowpass_hz > before.occluded_lowpass_hz);
    // a listener with a clear line ignores portals
    const audio::Result side = a.evaluate(g, src, {0.0f, 1.5f, 8.0f, 0.0f}, Sound::Gunshot);
    CHECK(side.path == 0);
}

TEST_CASE("acoustics: RT60 from the six-ray shoebox matches Sabine; open air is dry, a warehouse rings", "[acoustics]") {
    using world::Material;
    using namespace world::flags;
    // a closed concrete room, inside 8 x 4 x 6 m
    world::GeometryWorld g;
    g.add_box({-5, -1, -4}, {5, 0, 4}, Material::Concrete, Solid);       // floor
    g.add_box({-5, 4, -4}, {5, 5, 4}, Material::Concrete, Solid);        // ceiling
    g.add_box({-5, 0, -4}, {-4, 4, 4}, Material::Concrete, Solid);       // west  x = -4
    g.add_box({4, 0, -4}, {5, 4, 4}, Material::Concrete, Solid);         // east  x = 4
    g.add_box({-4, 0, -4}, {4, 4, -3}, Material::Concrete, Solid);       // south z = -3
    g.add_box({-4, 0, 3}, {4, 4, 4}, Material::Concrete, Solid);         // north z = 3
    const float lx = 8.0f, lz = 6.0f, ly = 4.0f;
    const float v = lx * ly * lz;
    const float a = (ly * lz + ly * lx + lx * lz) * 2.0f * 0.10f + 4.0f * 0.003f * v;
    const float rt = audio::Acoustics::room_rt60(g, {0.0f, 1.5f, 0.0f, 0.0f});
    CHECK(rt == Catch::Approx(0.161f * v / a).epsilon(1e-4));
    CHECK(rt > 1.0f);

    // open ground: escaping rays are 6 m open faces with absorption 1
    const float open = audio::Acoustics::room_rt60(open_ground(), {0.0f, 1.5f, 0.0f, 0.0f});
    CHECK(open < 0.5f);
    CHECK(open >= audio::kMinRt60);

    // a 30 x 8 x 20 m concrete warehouse rings for seconds
    world::GeometryWorld w;
    w.add_box({-16, -1, -11}, {16, 0, 11}, Material::Concrete, Solid);
    w.add_box({-16, 8, -11}, {16, 9, 11}, Material::Steel, Solid);
    w.add_box({-16, 0, -11}, {-15, 8, 11}, Material::Concrete, Solid);
    w.add_box({15, 0, -11}, {16, 8, 11}, Material::Concrete, Solid);
    w.add_box({-15, 0, -11}, {15, 8, -10}, Material::Concrete, Solid);
    w.add_box({-15, 0, 10}, {15, 8, 11}, Material::Concrete, Solid);
    const float hall = audio::Acoustics::room_rt60(w, {0.0f, 1.5f, 0.0f, 0.0f});
    CHECK(hall > 2.0f);
    CHECK(hall > rt);
    CHECK(hall <= audio::kMaxRt60);
}

TEST_CASE("acoustics: a supersonic round cracks past within 2.5 m, not on a hit and not behind the muzzle", "[acoustics]") {
    const Vec3 head{0.0f, 1.6f, 0.0f, 0.0f};
    Vec3 p{};
    float miss = 0.0f;
    REQUIRE(audio::snap_point({-30.0f, 1.6f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, head, p, miss));
    CHECK(miss == Catch::Approx(1.0f));
    CHECK(p.x == Catch::Approx(0.0f));
    CHECK_FALSE(audio::snap_point({-30.0f, 1.6f, 0.1f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, head, p, miss));  // a hit
    CHECK_FALSE(audio::snap_point({-30.0f, 1.6f, 4.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, head, p, miss));  // too wide
    CHECK_FALSE(audio::snap_point({5.0f, 1.6f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, head, p, miss));    // going away
}

TEST_CASE("hitstop: -24 dB for exactly 120 ms, then a 60 ms release; a retrigger restarts the hold", "[acoustics]") {
    audio::Hitstop h;
    CHECK(h.ambient_gain(0) == 1.0f);
    CHECK(h.trigger(1000) == audio::kDuckHoldSub);
    CHECK(h.ambient_gain(999) == 1.0f);
    CHECK(h.ambient_gain(1000) == audio::kDuckGain);
    CHECK(h.ambient_gain(1000 + 7199) == audio::kDuckGain);
    CHECK(h.ducking(1000 + 7199));
    CHECK_FALSE(h.ducking(1000 + 7200));
    CHECK(h.ambient_gain(1000 + 7200) == audio::kDuckGain);          // release starts from the floor
    CHECK(h.ambient_gain(1000 + 7200 + 1800) == Catch::Approx(0.5f * (1.0f + audio::kDuckGain)));
    CHECK(h.ambient_gain(1000 + 7200 + 3600) == 1.0f);
    (void)h.trigger(5000);
    CHECK(h.ambient_gain(5000 + 7000) == audio::kDuckGain);
    CHECK(h.count() == 2u);
}

// ---------------------------------------------------------------------------
//  Simulation
// ---------------------------------------------------------------------------
TEST_CASE("sim: a lethal execution ducks the ambient bus 120 ms, then the slam and its 48 Hz LFE land", "[acoustics]") {
    auto s = make_sim();
    s->tick(sim::CommandFrame{});
    s->set_weapons(WeaponId::CqcBlade, WeaponId::CqcBlade);
    park_others(*s, {3});
    const ecs::Entity victim = s->agent_entity(3);
    const Vec3 kira{2.0f, 0.0f, -0.9f, 0.0f};
    const Vec3 vp{2.0f, 0.0f, -1.9f, 0.0f};
    s->teleport_player(kira);
    s->teleport_agent(victim, vp);
    s->set_agent_suspicion(victim, 0.8f);
    sim::CommandFrame c{};
    c.aim_yaw = yaw_to(kira, vp);
    c.fire = 1;
    s->tick(c);
    REQUIRE(s->grapple().active());
    CHECK(s->ambient_duck_gain() == 1.0f);                   // the grab does not duck
    c.fire = 0;
    const audio::Cue* exe = nullptr;
    std::vector<audio::Cue> at_resolve;
    for (int i = 0; i < 30 && s->grapple().active(); ++i) {
        s->tick(c);
        if (!exe) {
            at_resolve = s->sound_cues();
            exe = find_cue(at_resolve, Sound::Execution);
        }
    }
    REQUIRE(exe != nullptr);
    CHECK(s->world().get<ecs::Health>(victim)->current == 0.0f);
    CHECK(exe->delay_sub == audio::kDuckHoldSub);            // transient + LFE after the 120 ms duck
    CHECK(exe->r.lfe_hz == 48.0f);
    CHECK(exe->r.lfe_sub_gain > 0.3f);
    CHECK(exe->r.direct_gain > 0.3f);                        // 1 m away, clear line
    CHECK(s->stats().hitstop_ducks == 1u);
    // the duck starts on the resolve tick's master time and holds 7,200
    // subticks: the clock now reads +1,000 ... +7,000 after the next six ticks
    const uint64_t t0 = s->hitstop().start();
    CHECK(s->audio_subtick() - t0 == 1000u);
    CHECK(db(s->ambient_duck_gain()) == Catch::Approx(-24.0f).margin(1e-3));
    for (int i = 1; i <= 6; ++i) {
        s->tick(c);
        INFO("tick +" << i);
        CHECK(s->audio_subtick() - t0 < audio::kDuckHoldSub);
        CHECK(s->ambient_duck_gain() == audio::kDuckGain);
    }
    s->tick(c);                                              // 8,000 subticks: 120 ms are over, releasing
    CHECK(s->ambient_duck_gain() > audio::kDuckGain);
    for (int i = 0; i < 4; ++i) s->tick(c);
    CHECK(s->ambient_duck_gain() == 1.0f);

    // a carbine shot is a gunshot with casings, and never ducks
    s->set_weapons(WeaponId::Carbine800, WeaponId::Carbine800);
    sim::CommandFrame f{};
    f.fire = 1;
    f.aim_pitch = 1.2f;                                      // into the rain, hitting nothing
    s->tick(f);
    const audio::Cue* shot = find_cue(s->sound_cues(), Sound::Gunshot);
    REQUIRE(shot != nullptr);
    CHECK(shot->delay_sub == 0u);
    CHECK(shot->r.lfe_hz == 50.0f);
    const audio::Cue* brass = find_cue(s->sound_cues(), Sound::Casing);
    REQUIRE(brass != nullptr);
    CHECK(brass->delay_sub == 21000u);                       // lands 0.35 s later
    CHECK(s->ambient_duck_gain() == 1.0f);
    CHECK(s->stats().hitstop_ducks == 1u);
}

TEST_CASE("sim: a structural failure ducks, slams, and Kira hears the next shot through the gap it made", "[acoustics]") {
    auto s = make_sim();
    s->tick(sim::CommandFrame{});
    // the first member of the first structural graph
    REQUIRE(s->graph().count() > 0);
    const uint32_t m = 0;
    const uint32_t box = s->graph().member(m).box;
    REQUIRE(s->geometry().active(box));
    s->damage_member(m, 1.0e6f);
    REQUIRE_FALSE(s->geometry().active(box));
    const audio::Cue* col = find_cue(s->sound_cues(), Sound::Collapse);
    REQUIRE(col != nullptr);
    CHECK(col->delay_sub == audio::kDuckHoldSub);
    CHECK(col->r.lfe_hz == 45.0f);
    CHECK(col->r.lfe_sub_gain > 0.0f);
    CHECK(db(s->ambient_duck_gain()) == Catch::Approx(-24.0f).margin(1e-3));
    CHECK(s->stats().acoustic_portals_opened >= 1u);
    bool registered = false;
    for (uint32_t p : s->acoustics().portals()) registered |= (p == box);
    CHECK(registered);
}

TEST_CASE("sim: the Venom heartbeat pulses at 100 bpm with 55 Hz LFE, and stops with the dose", "[acoustics]") {
    auto s = make_sim();
    s->tick(sim::CommandFrame{});
    std::vector<uint64_t> beats;
    for (int i = 0; i < 60; ++i) {
        s->tick(sim::CommandFrame{});
        CHECK(find_cue(s->sound_cues(), Sound::Heartbeat) == nullptr);
    }
    sim::CommandFrame v{};
    v.venom = 1;
    for (int i = 0; i < 120; ++i) {
        s->tick(v);
        v.venom = 0;
        if (const audio::Cue* h = find_cue(s->sound_cues(), Sound::Heartbeat)) {
            beats.push_back(h->tick);
            CHECK(h->r.lfe_hz == 55.0f);
            CHECK(h->r.lfe_sub_gain > 0.5f);                 // her own chest
        }
    }
    REQUIRE(s->venom_active());
    REQUIRE(beats.size() >= 3);
    for (size_t i = 1; i < beats.size(); ++i) CHECK(beats[i] - beats[i - 1] == 36u);
    // run the dose out: no heartbeat after
    for (int i = 0; i < 600 && s->venom_active(); ++i) s->tick(sim::CommandFrame{});
    REQUIRE_FALSE(s->venom_active());
    s->tick(sim::CommandFrame{});
    CHECK(find_cue(s->sound_cues(), Sound::Heartbeat) == nullptr);
}

TEST_CASE("sim: m4 is heard - gunfire, supersonic snaps, brass, radio, the collapse, the heartbeat - deterministically, hash untouched", "[acoustics]") {
    const campaign::Mission mission = campaign::mission_by_id("m4");
    const campaign::Mission* m = &mission;
    auto run = [&](std::map<int, uint32_t>& kinds, std::vector<float>& stream) {
        auto s = make_sim(m->mask_in, m->path);
        campaign::Bot bot = m->make_bot();
        for (int t = 0; t < m->max_ticks && !s->mission().completed() && s->player_health() > 0.0f; ++t) {
            s->tick(bot.frame(*s));
            for (const audio::Cue& c : s->sound_cues()) {
                ++kinds[static_cast<int>(c.kind)];
                stream.push_back(static_cast<float>(c.tick));
                stream.push_back(c.r.direct_gain);
                stream.push_back(c.r.occluded_lowpass_hz);
                stream.push_back(c.r.room_size_reverb_decay);
                stream.push_back(c.r.lfe_sub_gain);
                // every cue is a sane, bounded number
                CHECK(c.r.direct_gain >= 0.0f);
                CHECK(c.r.direct_gain <= 1.0f);
                CHECK(c.r.lfe_sub_gain >= 0.0f);
                CHECK(c.r.lfe_sub_gain <= 1.0f);
                CHECK(c.r.occluded_lowpass_hz > 0.0f);
                CHECK(c.r.occluded_lowpass_hz <= audio::kClearHz);
                CHECK(c.r.room_size_reverb_decay >= audio::kMinRt60);
                CHECK(c.r.room_size_reverb_decay <= audio::kMaxRt60);
            }
        }
        REQUIRE(s->mission().completed());
        return s->state_hash();
    };
    std::map<int, uint32_t> k1, k2;
    std::vector<float> s1, s2;
    const uint64_t h1 = run(k1, s1);
    const uint64_t h2 = run(k2, s2);
    CHECK(h1 == h2);
    CHECK(s1 == s2);                                         // bit-identical cue stream
    CHECK(k1[static_cast<int>(Sound::Gunshot)] > 10u);       // Grid and Delta exchanging fire
    CHECK(k1[static_cast<int>(Sound::Snap)] > 0u);           // rounds past Kira's head
    CHECK(k1[static_cast<int>(Sound::Casing)] > 0u);
    CHECK(k1[static_cast<int>(Sound::Suppressed)] + k1[static_cast<int>(Sound::Shotgun)] > 0u);
    CHECK(k1[static_cast<int>(Sound::Radio)] > 0u);           // a Grid radio keying up
    CHECK(k1[static_cast<int>(Sound::Collapse)] > 0u);        // the crucible line coming down
    CHECK(k1[static_cast<int>(Sound::Heartbeat)] > 0u);       // the dash out under Venom

    // audio is presentation: the m4 hash with acoustics equals the gate-24
    // campaign run (same bot, same commands) - checked here by re-running with
    // the trace (and so the cue backlog) enabled
    auto s = make_sim(m->mask_in, m->path);
    s->set_trace_enabled(true, 2);
    campaign::Bot bot = m->make_bot();
    for (int t = 0; t < m->max_ticks && !s->mission().completed() && s->player_health() > 0.0f; ++t)
        s->tick(bot.frame(*s));
    CHECK(s->state_hash() == h1);
    uint32_t traced = 0, dropped = 0;
    for (const sim::TraceSample& smp : s->trace()) { traced += smp.cue_count; dropped += smp.cues_dropped; }
    CHECK(traced > 0u);
    CHECK(traced + dropped >= k1[static_cast<int>(Sound::Gunshot)]);
}
