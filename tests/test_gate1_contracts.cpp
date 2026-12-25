#include "catch_amalgamated.hpp"

#include "core/telemetry_ring.hpp"
#include "physics/firearms_fsm.hpp"

using namespace gridfall;

TEST_CASE("telemetry: SpscRing push/pop ordering, full drop counter, reset", "[gate1][telemetry]") {
    telemetry::SpscRing<4> ring;
    REQUIRE(ring.size_approx() == 0);
    REQUIRE(ring.dropped() == 0);

    for (uint32_t i = 1; i <= 4; ++i) {
        telemetry::Record r{};
        r.tick = i * 10;
        r.subtick = i;
        r.kind = static_cast<uint16_t>(telemetry::EventKind::PhaseDuration);
        r.a = i;
        r.value = static_cast<float>(i) * 0.25f;
        CHECK(ring.push(r));
    }
    CHECK(ring.size_approx() == 4);

    // 5th push must drop without overwriting
    telemetry::Record extra{};
    extra.tick = 999;
    CHECK_FALSE(ring.push(extra));
    CHECK(ring.dropped() == 1);

    for (uint32_t i = 1; i <= 4; ++i) {
        telemetry::Record out{};
        REQUIRE(ring.pop(out));
        CHECK(out.tick == i * 10);
        CHECK(out.a == i);
        CHECK(out.value == Catch::Approx(static_cast<float>(i) * 0.25f));
    }
    telemetry::Record empty{};
    CHECK_FALSE(ring.pop(empty));
    CHECK(ring.size_approx() == 0);

    ring.reset();
    CHECK(ring.dropped() == 0);
}

TEST_CASE("firearms: closed-bolt 30+1 tactical reload retains partial mag and never racks", "[gate1][firearms]") {
    firearms::PlatformSpec rifle{};
    rifle.bolt_type = firearms::BoltType::ClosedBolt;
    rifle.has_lrbho = true;
    rifle.mag_cap = 30;
    rifle.hob_m = 0.066f;
    rifle.zero_dist_m = 50.0f;

    firearms::WeaponState w{};
    w.init_loaded(rifle, 2, true);
    REQUIRE(w.total_loaded_rounds() == 31);
    REQUIRE(w.chambered);
    REQUIRE(w.mag_rounds == 30);

    for (int i = 0; i < 5; ++i) {
        REQUIRE(w.pull_trigger() == firearms::FireResult::Fired);
    }
    CHECK(w.chambered);
    CHECK(w.mag_rounds == 25);
    CHECK(w.total_loaded_rounds() == 26);

    // Tactical reload preserves chambered +1, seats full 30-rd mag, retains 25-rd mag
    REQUIRE(w.reload() == firearms::ReloadResult::TacticalNoRack);
    CHECK(w.chambered);
    CHECK(w.mag_rounds == 30);
    CHECK(w.total_loaded_rounds() == 31);
    CHECK(w.racks_performed == 0);
    CHECK(w.bolt_releases == 0);
    CHECK(w.pouch.count == 2);
    CHECK(w.pouch.total_rounds() == 55); // 30 + 25 retained
}

TEST_CASE("firearms: closed-bolt LRBHO locks open on empty and releases on dry reload", "[gate1][firearms]") {
    firearms::PlatformSpec rifle{};
    rifle.bolt_type = firearms::BoltType::ClosedBolt;
    rifle.has_lrbho = true;
    rifle.mag_cap = 30;

    firearms::WeaponState w{};
    w.init_loaded(rifle, 1, true);
    for (int i = 0; i < 31; ++i) {
        REQUIRE(w.pull_trigger() == firearms::FireResult::Fired);
    }
    CHECK_FALSE(w.chambered);
    CHECK(w.mag_rounds == 0);
    CHECK(w.action == firearms::ActionState::BoltLockedOpen);
    CHECK(w.pull_trigger() == firearms::FireResult::BoltIsLocked);

    REQUIRE(w.reload() == firearms::ReloadResult::DryWithBoltRelease);
    CHECK(w.chambered);
    CHECK(w.mag_rounds == 29);
    CHECK(w.total_loaded_rounds() == 30);
    CHECK(w.bolt_releases == 1);
    CHECK(w.racks_performed == 0);
}

TEST_CASE("firearms: closed-bolt without LRBHO closes empty and requires rack", "[gate1][firearms]") {
    firearms::PlatformSpec smg{};
    smg.bolt_type = firearms::BoltType::ClosedBolt;
    smg.has_lrbho = false;
    smg.mag_cap = 30;

    firearms::WeaponState w{};
    w.init_loaded(smg, 1, true);
    for (int i = 0; i < 31; ++i) {
        REQUIRE(w.pull_trigger() == firearms::FireResult::Fired);
    }
    CHECK(w.action == firearms::ActionState::EmptyClosed);
    CHECK(w.pull_trigger() == firearms::FireResult::DryClick);

    REQUIRE(w.reload() == firearms::ReloadResult::DryWithRackRequired);
    CHECK(w.chambered);
    CHECK(w.mag_rounds == 29);
    CHECK(w.racks_performed == 1);
}

TEST_CASE("firearms: open-bolt 30+0 never holds chambered round", "[gate1][firearms]") {
    firearms::PlatformSpec open_smg{};
    open_smg.bolt_type = firearms::BoltType::OpenBolt;
    open_smg.has_lrbho = false;
    open_smg.mag_cap = 30;

    firearms::WeaponState w{};
    w.init_loaded(open_smg, 1, true);
    CHECK_FALSE(w.chambered);
    CHECK(w.total_loaded_rounds() == 30);

    for (int i = 0; i < 10; ++i) {
        REQUIRE(w.pull_trigger() == firearms::FireResult::Fired);
    }
    CHECK_FALSE(w.chambered);
    CHECK(w.mag_rounds == 20);

    REQUIRE(w.reload() == firearms::ReloadResult::OpenBoltSeated);
    CHECK_FALSE(w.chambered);
    CHECK(w.mag_rounds == 30);
    CHECK(w.pouch.count == 1);
    CHECK(w.pouch.total_rounds() == 20);
}

TEST_CASE("firearms: height-over-bore low-impact offset at 5 m with 50 m zero", "[gate1][firearms]") {
    const float y0 = firearms::WeaponState::hob_offset_y(0.0f, 0.066f, 50.0f);
    const float y5 = firearms::WeaponState::hob_offset_y(5.0f, 0.066f, 50.0f);
    const float y50 = firearms::WeaponState::hob_offset_y(50.0f, 0.066f, 50.0f);
    CHECK(y0 == Catch::Approx(-0.066f).margin(1e-6f));
    CHECK(y5 == Catch::Approx(-0.0594f).margin(1e-6f)); // 5.94 cm low at 5 m
    CHECK(y50 == Catch::Approx(0.0f).margin(1e-6f));
}
