// WS-7: deterministic .gsav save / load (src/sim/save_state.hpp)
//
// The contract: save at tick T, load into a fresh Simulation, feed both the
// same commands, and state_hash() agrees on every one of the next 300 ticks.
// Proven here on synthetic Rainline combat and on m2-m5 played by the
// campaign bot, at ticks picked for hard states: Venom running, a CQC
// execution lock, the hitstop duck, a structural collapse in progress.
#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "core/config.hpp"
#include "core/save_fields.hpp"
#include "sim/save_state.hpp"
#include "sim/simulation.hpp"
#include "campaign_scripts.hpp"

using namespace gridfall;

namespace {

constexpr const char* kCfg = "content/data/gameplay.cfg";
constexpr const char* kM1 = "content/missions/bin/m1_rainline_infiltration.gmb";

std::unique_ptr<sim::Simulation> fresh(uint16_t mask, const char* path, bool trace) {
    core::Config cfg;
    REQUIRE(cfg.load(kCfg));
    auto s = std::make_unique<sim::Simulation>();
    s->set_winters_files(mask);
    REQUIRE(s->init(cfg, path));
    s->set_trace_enabled(trace, 2);
    return s;
}

// Rainline under fire: walk in, shoot, pop Venom, turn, keep shooting.
sim::CommandFrame m1_frame(uint64_t t) {
    sim::CommandFrame c{};
    c.move_z = (t % 240) < 180 ? 1.0f : -0.6f;
    c.move_x = (t % 97) < 40 ? 0.5f : -0.3f;
    c.aim_yaw = 0.002f * static_cast<float>(t % 900);
    c.aim_pitch = -0.02f;
    c.fire = (t % 7) < 3 ? 1 : 0;
    c.fire_left = (t % 11) < 2 ? 1 : 0;
    c.venom = (t > 200 && t < 206) ? 1 : 0;
    c.sprint = (t % 300) < 60 ? 1 : 0;
    c.crouch = (t % 500) > 430 ? 1 : 0;
    return c;
}

std::string tmp_path(const std::string& tag) { return "build/test_ws7_" + tag + ".gsav"; }

// Save `a` (at its current tick) to disk, load into a brand-new Simulation,
// then run both through frames[from .. from + n) and require the same hash
// every tick and byte-identical re-saves at the end.
void check_resume(sim::Simulation& a, const std::vector<sim::CommandFrame>& frames, size_t from, size_t n,
                  const std::string& tag) {
    const std::string path = tmp_path(tag);
    save::Info wrote;
    std::string err;
    REQUIRE(save::write_file(a, path.c_str(), &err, &wrote));
    CHECK(wrote.tick == a.tick_count());
    CHECK(wrote.state_hash == a.state_hash());
    CHECK(wrote.winters_mask == a.winters_files());

    auto b = std::make_unique<sim::Simulation>();
    save::Info read;
    INFO(tag << ": " << err);
    REQUIRE(save::read_file(*b, path.c_str(), &err, &read));
    CHECK(read.tick == wrote.tick);
    REQUIRE(b->state_hash() == a.state_hash());          // identical before a single tick
    CHECK(b->winters_files() == a.winters_files());
    CHECK(b->has_checkpoint() == a.has_checkpoint());

    size_t diverged = 0, first = 0;
    for (size_t i = 0; i < n; ++i) {
        const sim::CommandFrame f = from + i < frames.size() ? frames[from + i] : sim::CommandFrame{};
        a.tick(f);
        b->tick(f);
        if (a.state_hash() != b->state_hash() && diverged++ == 0) first = i + 1;
    }
    INFO(tag << ": first divergence " << first << " ticks after the load");
    CHECK(diverged == 0);
    CHECK(a.tick_count() == wrote.tick + n);
    CHECK(save::serialize(a) == save::serialize(*b));    // nothing hidden diverged either
    std::remove(path.c_str());
}

// A layout-pass fixture: one member forgotten, one listed twice.
struct GoodFix  { float a = 1.0f; std::vector<int> v; double d = 2.0; uint8_t b = 3; GF_SAVE_FIELDS(a, v, d, b) };
struct MissFix  { float a = 1.0f; std::vector<int> v; float forgotten = 0.0f; double d = 2.0; GF_SAVE_FIELDS(a, v, d) };
struct VecFix   { float a = 1.0f; std::vector<int> forgotten; double d = 2.0; GF_SAVE_FIELDS(a, d) };
struct TwiceFix { float a = 1.0f; std::vector<int> v; GF_SAVE_FIELDS(a, v, a) };

template <class T> std::vector<std::string> layout_errors() {
    save::Layout l;
    T obj{};
    save::io(l, obj);
    return l.errors;
}

} // namespace

TEST_CASE("every byte of every saved type is saved or alignment padding", "[save]") {
    const save::LayoutReport r = save::check_layout();
    for (const std::string& e : r.errors) UNSCOPED_INFO(e);
    CHECK(r.errors.empty());
    CHECK(r.classes >= 16);          // Simulation + the 15 classes it owns that hold containers
    CHECK(r.members >= 200);
    CHECK(r.fingerprint == save::layout_fingerprint());

    CHECK(layout_errors<GoodFix>().empty());
    const auto miss = layout_errors<MissFix>();
    REQUIRE(miss.size() == 1);
    CHECK(miss[0].find("after 'v'") != std::string::npos);
    const auto vec = layout_errors<VecFix>();
    REQUIRE(vec.size() == 1);
    CHECK(vec[0].find("after 'a'") != std::string::npos);
    const auto twice = layout_errors<TwiceFix>();
    REQUIRE(twice.size() == 1);
    CHECK(twice[0].find("overlaps") != std::string::npos);
}

TEST_CASE("the byte-run codec round-trips and rejects damage", "[save]") {
    std::vector<uint8_t> in;
    uint32_t x = 0x9E3779B9u;
    for (int i = 0; i < 5000; ++i) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; in.push_back(static_cast<uint8_t>(x)); }
    in.insert(in.end(), 70000, 0);           // a long run (530 tokens)
    in.insert(in.end(), 3, 0xFF);            // the shortest run
    in.push_back(1); in.push_back(1);        // two equal bytes stay literal
    in.insert(in.end(), 129, 7);             // runs either side of the 130 cap
    in.insert(in.end(), 131, 8);
    const std::vector<uint8_t> packed = save::pack(in);
    CHECK(packed.size() < in.size() / 10);
    std::vector<uint8_t> out;
    REQUIRE(save::unpack(packed.data(), packed.size(), in.size(), out));
    CHECK(out == in);
    CHECK(save::pack({}).empty());
    REQUIRE(save::unpack(nullptr, 0, 0, out));
    CHECK(out.empty());
    CHECK_FALSE(save::unpack(packed.data(), packed.size() - 1, in.size(), out));     // cut short
    CHECK_FALSE(save::unpack(packed.data(), packed.size(), in.size() - 1, out));     // longer than declared
}

TEST_CASE("Rainline: save at T, reload, T+300 matches the uninterrupted run", "[save]") {
    std::vector<sim::CommandFrame> frames;
    for (uint64_t t = 0; t < 1400; ++t) frames.push_back(m1_frame(t));
    for (const size_t T : {size_t{0}, size_t{1}, size_t{203}, size_t{420}, size_t{900}}) {
        auto a = fresh(0, kM1, true);
        for (size_t t = 0; t < T; ++t) a->tick(frames[t]);
        if (T == 203) REQUIRE(a->venom_active());          // inside the Venom window
        check_resume(*a, frames, T, 300, "m1_" + std::to_string(T));
    }
}

TEST_CASE("campaign m2-m5: saves in the hard states resume identically", "[save]") {
    int seen_venom = 0, seen_grapple = 0, seen_duck = 0, seen_collapse = 0;
    for (const campaign::Mission& m : campaign::kMissions) {
        // the uninterrupted run, recording commands and where the hard states are
        std::vector<sim::CommandFrame> frames;
        size_t t_venom = 0, t_grapple = 0, t_duck = 0, t_collapse = 0;
        {
            auto a = fresh(m.mask_in, m.path, false);
            campaign::Bot bot = m.make_bot();
            uint32_t destroyed = a->graph().destroyed_count();
            for (int t = 0; t < m.max_ticks && !a->mission().completed() && a->player_health() > 0.0f; ++t) {
                frames.push_back(bot.frame(*a));
                a->tick(frames.back());
                const size_t now = frames.size();
                if (!t_venom && a->venom_active()) t_venom = now;
                if (!t_grapple && a->grapple().active()) t_grapple = now;
                if (!t_duck && a->hitstop().ducking(a->audio_subtick())) t_duck = now;
                if (!t_collapse && a->graph().destroyed_count() > destroyed) t_collapse = now;
                destroyed = a->graph().destroyed_count();
            }
            REQUIRE(a->mission().completed());
        }
        seen_venom += t_venom != 0; seen_grapple += t_grapple != 0; seen_duck += t_duck != 0; seen_collapse += t_collapse != 0;
        std::printf("[save] %s: %zu ticks, saved at thirds + venom %zu, grapple %zu, duck %zu, collapse %zu\n", m.id,
                    frames.size(), t_venom, t_grapple, t_duck, t_collapse);
        std::vector<size_t> at = {frames.size() / 3, (2 * frames.size()) / 3};
        for (size_t t : {t_venom, t_grapple, t_duck, t_collapse}) if (t) at.push_back(t);
        UNSCOPED_INFO(m.id << ": " << frames.size() << " ticks; venom " << t_venom << ", grapple " << t_grapple
                  << ", duck " << t_duck << ", collapse " << t_collapse);
        CHECK(at.size() >= 4);
        for (const size_t T : at) {
            auto a = fresh(m.mask_in, m.path, true);
            for (size_t t = 0; t < T; ++t) a->tick(frames[t]);
            check_resume(*a, frames, T, 300, std::string(m.id) + "_" + std::to_string(T));
        }
    }
    // across the campaign every hard state was saved and resumed at least once
    CHECK(seen_venom > 0);
    CHECK(seen_grapple > 0);
    CHECK(seen_duck > 0);
    CHECK(seen_collapse > 0);
}

TEST_CASE("the Winters Files mask travels in the header and the state", "[save]") {
    const campaign::Mission m = campaign::mission_by_id("m4");
    auto a = fresh(m.mask_in, m.path, false);
    for (int t = 0; t < 30; ++t) a->tick(sim::CommandFrame{});
    save::Info info;
    const std::vector<uint8_t> bytes = save::serialize(*a, &info);
    CHECK(info.winters_mask == m.mask_in);
    auto b = fresh(0, kM1, false);                      // a used Simulation on another mission
    for (int t = 0; t < 77; ++t) b->tick(m1_frame(static_cast<uint64_t>(t)));
    std::string err;
    REQUIRE(save::deserialize(*b, bytes.data(), bytes.size(), &err));
    CHECK(b->winters_files() == m.mask_in);
    CHECK(b->tick_count() == 30);
    CHECK(b->state_hash() == a->state_hash());
    for (int t = 0; t < 120; ++t) { a->tick(sim::CommandFrame{}); b->tick(sim::CommandFrame{}); }
    CHECK(b->state_hash() == a->state_hash());
}

TEST_CASE("damaged, truncated and foreign files are refused by name", "[save]") {
    auto a = fresh(0, kM1, false);
    for (uint64_t t = 0; t < 60; ++t) a->tick(m1_frame(t));
    const std::vector<uint8_t> good = save::serialize(*a);
    auto b = std::make_unique<sim::Simulation>();
    std::string err;
    auto flip = [&](size_t at, uint8_t mask) {
        std::vector<uint8_t> x = good;
        if (at < x.size()) x[at] = static_cast<uint8_t>(x[at] ^ mask);
        return x;
    };
    auto refuse = [&](std::vector<uint8_t> bytes, const char* needle) {
        err.clear();
        CHECK_FALSE(save::deserialize(*b, bytes.data(), bytes.size(), &err));
        INFO(err);
        CHECK(err.find(needle) != std::string::npos);
    };
    refuse(flip(save::kHeaderBytes + (good.size() - save::kHeaderBytes) / 2, 0x40), "checksum");
    refuse(std::vector<uint8_t>(good.begin(), good.end() - 1), "truncated");
    refuse(flip(0, 'X' ^ 'G'), "bad magic");
    refuse(flip(4, 8), "version");
    refuse(flip(12, 1), "incompatible build");
    refuse(flip(28, 1), "header says");                          // the recorded state hash
    refuse(std::vector<uint8_t>(good.begin(), good.begin() + 10), "too short");
    REQUIRE(save::deserialize(*b, good.data(), good.size(), &err));  // and the real one still loads
    CHECK(b->state_hash() == a->state_hash());
}

// ---------------------------------------------------------------------------
//  the developer console (src/sim/console.hpp, vision Area 6)
// ---------------------------------------------------------------------------
namespace {
sim::CommandFrame calm(uint64_t t) { sim::CommandFrame c = m1_frame(t); c.venom = 0; return c; }

uint32_t live_vehicles(const sim::Simulation& s) {
    uint32_t n = 0;
    for (uint32_t v = 0; v < vehicles::kMaxVehicles; ++v) n += s.vehicles().active[v] ? 1u : 0u;
    return n;
}
} // namespace

TEST_CASE("console: the parser takes the ten commands and refuses the rest", "[console]") {
    console::Command c;
    std::string err;
    const char* good[] = {"god", "GOD on", "god off", "venom_inf", "venom_trigger", "set_heat 0", "set_heat 6",
                          "set_ai normal", "set_ai Detection", "set_ai alert", "set_ai evasion", "set_ai searching",
                          "spawn_veh car", "spawn_veh apc", "spawn_veh heli", "spawn_veh tank", "demolish",
                          "demolish 12.5", "give_all", "noclip", "  noclip   1 ", "timescale 0.05", "timescale 2",
                          "help", "tip 4 -2", "TIP -12.5 3e1", "tip 9999 -9999"};
    for (const char* line : good) { INFO(line); CHECK(console::parse(line, c, &err)); }
    REQUIRE(console::parse("timescale 0.25", c, &err));
    CHECK(c.op == console::Op::Timescale);
    CHECK(c.i == 250);
    REQUIRE(console::parse("set_ai evasion", c, &err));
    CHECK(c.i == ai::aistate::Evasion);
    REQUIRE(console::parse("spawn_veh heli", c, &err));
    CHECK(c.i == static_cast<int32_t>(vehicles::VehicleType::Apache));
    REQUIRE(console::parse("tip -12.5 4", c, &err));
    CHECK(c.op == console::Op::Tip);
    CHECK(c.f == -12.5f);
    CHECK(c.g == 4.0f);
    const char* bad[] = {"", "   ", "godmode", "god maybe", "set_heat", "set_heat 7", "set_heat 2.5", "set_heat x",
                         "set_ai panic", "spawn_veh boat", "demolish -1", "demolish 0", "demolish 9 9",
                         "timescale 0.01", "timescale 2.5", "timescale fast", "give_all now", "venom_trigger 1",
                         "tip", "tip 4", "tip 4 x", "tip 1e4 0", "tip 0 -10000", "tip nan 0"};
    for (const char* line : bad) { INFO(line); CHECK_FALSE(console::parse(line, c, &err)); CHECK_FALSE(err.empty()); }
    CHECK(console::parse("frobnicate", c, &err) == false);
    CHECK(err.find("unknown command") != std::string::npos);
}

TEST_CASE("console: god, venom_inf, venom_trigger", "[console]") {
    // without god this fight costs Kira health; with it, none
    float lowest_mortal = 1e9f;
    {
        auto s = fresh(0, kM1, false);
        for (uint64_t t = 0; t < 900; ++t) { s->tick(calm(t)); lowest_mortal = std::min(lowest_mortal, s->player_health()); }
    }
    REQUIRE(lowest_mortal < 99.0f);
    auto g = fresh(0, kM1, false);
    std::string reply;
    REQUIRE(g->console_line("god", &reply));
    CHECK(reply.find("ON") != std::string::npos);
    CHECK(g->dev_god());
    const float start = g->player_health();
    float lowest_god = start;
    for (uint64_t t = 0; t < 900; ++t) { g->tick(calm(t)); lowest_god = std::min(lowest_god, g->player_health()); }
    CHECK(lowest_god == start);
    REQUIRE(g->console_line("god off"));
    CHECK_FALSE(g->dev_god());

    auto v = fresh(0, kM1, false);
    v->set_venom(false);                                   // empty meter: V alone could not inject
    v->tick(sim::CommandFrame{});
    CHECK_FALSE(v->venom_active());
    REQUIRE(v->console_line("venom_trigger"));
    v->tick(sim::CommandFrame{});
    CHECK(v->venom_active());
    CHECK(v->player_health() == Catch::Approx(v->player_health_max()));
    CHECK(v->player_health_max() >= 200.0f);               // the vision's 200 % surge
    // without venom_inf the dose runs out ...
    int ticks = 0;
    while (v->venom_active() && ticks < 4000) { v->tick(sim::CommandFrame{}); ++ticks; }
    CHECK_FALSE(v->venom_active());
    // ... with it, it never does
    REQUIRE(v->console_line("god on"));                   // standing still in Rainline for 50 s draws fire
    REQUIRE(v->console_line("venom_inf on"));
    REQUIRE(v->console_line("venom_trigger"));
    for (int t = 0; t < 3000; ++t) { v->tick(sim::CommandFrame{}); if (t > 0) REQUIRE(v->venom_active()); }
    CHECK(v->venom_meter() > 0.99f);
    CHECK(v->world_time_scale() == Catch::Approx(0.2f));
}

TEST_CASE("console: set_heat and set_ai drive the ladder and the threat matrix", "[console]") {
    auto s = fresh(0, kM1, false);
    s->tick(sim::CommandFrame{});
    REQUIRE(s->console_line("set_heat 4"));
    s->tick(sim::CommandFrame{});
    CHECK(s->heat_tier() == 4);
    REQUIRE(s->console_line("set_ai alert"));
    CHECK(s->sector_phase() == ai::aistate::Alert);
    CHECK(s->alarm());
    for (int t = 0; t < 30; ++t) s->tick(sim::CommandFrame{});
    CHECK(s->sector_phase() == ai::aistate::Alert);       // the matrix carries on from the forced phase
    std::string reply;
    REQUIRE(s->console_line("set_heat 0", &reply));
    CHECK(reply.find("NORMAL") != std::string::npos);
    CHECK(s->heat_tier() == 0);
    CHECK(s->sector_phase() == ai::aistate::Normal);
    CHECK_FALSE(s->alarm());
    REQUIRE(s->console_line("set_ai searching", &reply));
    CHECK(s->sector_phase() == ai::aistate::Searching);
    CHECK(reply.find("SEARCHING") != std::string::npos);
}

TEST_CASE("console: spawn_veh, demolish, give_all", "[console]") {
    auto s = fresh(0x007, "content/missions/bin/m2_alley_trap_phoenix.gmb", false);
    sim::CommandFrame look{};
    look.aim_yaw = 0.5f;
    s->tick(look);
    const uint32_t before = live_vehicles(*s);
    std::string reply;
    REQUIRE(s->console_line("spawn_veh heli", &reply));
    CHECK(live_vehicles(*s) == before + 1);
    // 6 m in front of Kira along her look direction
    const math::Vec3 p = s->player_pos();
    bool found = false;
    for (uint32_t v = 0; v < vehicles::kMaxVehicles; ++v) {
        if (!s->vehicles().active[v] || s->vehicles().type_at(v) != vehicles::VehicleType::Apache) continue;
        const float dx = s->vehicles().pos[v].x - p.x, dz = s->vehicles().pos[v].z - p.z;
        if (std::fabs(std::sqrt(dx * dx + dz * dz) - 6.0f) < 0.05f && dx > 0.0f && dz > 0.0f) found = true;
    }
    CHECK(found);

    const uint32_t down_before = s->graph().destroyed_count();
    REQUIRE(s->console_line("demolish 200", &reply));
    for (int t = 0; t < 240; ++t) s->tick(sim::CommandFrame{});
    CHECK(s->graph().destroyed_count() == s->graph().count());
    CHECK(s->graph().destroyed_count() > down_before);
    for (uint32_t b = 0; b < s->geometry().count(); ++b)
        if (s->geometry().box_flags(b) & world::flags::Destructible) CHECK_FALSE(s->geometry().active(b));

    auto k = fresh(0, kM1, false);                   // Rainline's kit is gated until File 02
    REQUIRE(k->kit_gated());
    REQUIRE(k->console_line("give_all", &reply));
    CHECK_FALSE(k->kit_gated());
}

TEST_CASE("console: noclip and timescale", "[console]") {
    auto s = fresh(0, kM1, false);
    sim::CommandFrame up{};
    up.move_z = 1.0f;
    up.aim_pitch = 1.2f;
    for (int t = 0; t < 120; ++t) s->tick(up);
    const float walked_y = s->player_pos().y;
    REQUIRE(s->console_line("noclip"));
    for (int t = 0; t < 120; ++t) s->tick(up);
    CHECK(s->player_pos().y > walked_y + 8.0f);           // straight up through the deck and the roof
    REQUIRE(s->console_line("noclip off"));

    auto w = fresh(0, kM1, false);
    w->tick(sim::CommandFrame{});
    REQUIRE(w->console_line("timescale 0.5"));
    CHECK(w->world_time_scale() == Catch::Approx(0.5f));
    const uint64_t t0 = w->tick_count();
    for (int t = 0; t < 60; ++t) w->tick(sim::CommandFrame{});
    CHECK(w->tick_count() == t0 + 60);                    // the sim clock never changes rate
    REQUIRE(w->console_line("timescale 2.0"));
    CHECK(w->world_time_scale() == Catch::Approx(2.0f));
    REQUIRE(w->console_line("timescale 1"));
    CHECK(w->world_time_scale() == Catch::Approx(1.0f));
}

TEST_CASE("console: a session is deterministic and survives save/load", "[console]") {
    auto script = [](sim::Simulation& s, uint64_t t) {
        if (t == 30) s.console_line("god");
        if (t == 60) s.console_line("timescale 0.5");
        if (t == 90) s.console_line("set_heat 5");
        if (t == 120) s.console_line("spawn_veh apc");
        if (t == 150) s.console_line("venom_trigger");
        if (t == 200) s.console_line("set_ai evasion");
    };
    auto a = fresh(0, kM1, false);
    auto b = fresh(0, kM1, false);
    auto plain = fresh(0, kM1, false);
    for (uint64_t t = 0; t < 260; ++t) {
        script(*a, t); script(*b, t);
        a->tick(calm(t)); b->tick(calm(t)); plain->tick(calm(t));
    }
    CHECK(a->state_hash() == b->state_hash());
    CHECK(a->state_hash() != plain->state_hash());
    CHECK(a->dev_commands() == 6);
    CHECK(plain->dev_commands() == 0);
    std::vector<sim::CommandFrame> frames;
    for (uint64_t t = 0; t < 600; ++t) frames.push_back(calm(t));
    CHECK(a->dev_god());
    check_resume(*a, frames, 260, 300, "console");
}
