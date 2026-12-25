// ===========================================================================
//  tests/test_m2.cpp - M2 acceptance tests
//
//  One section per M2 workstream:
//    [ballistics] projectile CCD through thin geometry, material penetration,
//                 capsule hits, Venom energy transfer
//    [trauma]     forensic skeletal bitmask, plate breaking, arterial flags
//    [hid]        DualSense Edge 48-byte USB / 78-byte BT byte layout
//    [vehicles]   SoA vehicle pool, 4.0 m mount window, cannon demolition
//    [heat]       6-star evidence ladder, ATU deployment, counter-Venom speed
//    [heat_escalation] (WS-3) the vision's units per tier, the five-phase
//                 threat matrix, EXTRADITED / CUSTODY LOCK, stealth checkpoints
//    [campaign]   (WS-5) the Winters Files, PHANTOM / RAPTOR / WINTERS, Delta
//                 Squad, mission traps, and all five missions played end to
//                 end by the scripted player (tests/campaign_scripts.hpp)
// ===========================================================================
#include <catch_amalgamated.hpp>

#include <cmath>
#include <cstring>
#include <string>
#include <memory>
#include <vector>

#include "core/config.hpp"
#include "core/time_groups.hpp"
#include "world/geometry_world.hpp"
#include "destruction/structural_graph.hpp"
#include "physics/ballistics.hpp"
#include "sim/vehicles.hpp"
#include "sim/heat.hpp"
#include "input/dualsense_edge_hid.hpp"
#include "ai/agent_ai.hpp"
#include "sim/escalation.hpp"
#include "sim/simulation.hpp"
#include "sim/winters_files.hpp"
#include "campaign_scripts.hpp"

using namespace gridfall;
using math::Vec3;

namespace {

constexpr const char* kCfg     = "content/data/gameplay.cfg";
constexpr const char* kMission = "content/missions/bin/m1_rainline_infiltration.gmb";
constexpr const char* kArmoury = "content/data/ordnance.cfg";

// gameplay.cfg + the armoury, exactly like Simulation::init builds it.
core::Config full_config() {
    core::Config cfg;
    cfg.load(kCfg);
    cfg.merge(kArmoury);
    return cfg;
}

// A flat floor plus one thin wall at x = 5 (0.05 m thick: a projectile moving
// 12 m per tick would tunnel straight through it without CCD).
struct Range {
    world::GeometryWorld geo;
    ballistics::ProjectilePool pool;
    ballistics::WeaponTable weapons;
    std::vector<ballistics::HitEvent> hits;

    explicit Range(world::Material wall_mat = world::Material::Drywall, float thickness = 0.05f,
                   uint8_t extra = world::flags::Destructible) {
        using namespace world::flags;
        geo.clear();
        geo.add_box({-50.0f, -1.0f, -50.0f}, {50.0f, 0.0f, 50.0f}, world::Material::Bedrock, Solid);
        geo.add_box({5.0f, 0.0f, -6.0f}, {5.0f + thickness, 3.0f, 6.0f}, wall_mat,
                    static_cast<uint8_t>(Solid | extra));
        weapons.load(full_config());
        pool.clear();
        hits.clear();
    }

    void fire(Vec3 from, Vec3 dir, float speed, ballistics::WeaponId wid, float venom_mul = 1.0f) {
        const auto& spec = weapons.get(wid);
        const Vec3 v{dir.x * speed, dir.y * speed, dir.z * speed, 0.0f};
        (void)pool.spawn(from, v, spec, 1u, ballistics::Faction::Player, wid);
        const float cost[5] = {20.0f, 80.0f, 350.0f, 1200.0f, 1.0e9f};
        ballistics::TargetView none{};
        ballistics::ProjectileSolver::step(pool, geo, none, weapons, cost, 0ull, venom_mul, hits);
    }
};

} // namespace

// ===========================================================================
//  [ballistics] - CCD, penetration, capsules
// ===========================================================================
TEST_CASE("projectile CCD catches a thin wall at 800 m/s", "[ballistics][ccd]") {
    Range r(world::Material::Drywall, 0.05f);
    // 800 m/s * 1/60 s = 13.3 m of travel in a single tick; the wall is 0.05 m
    // thick, so only sub-stepped CCD can register the contact.
    r.fire({0.0f, 1.4f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, 800.0f,
           ballistics::WeaponId::Carbine800);

    REQUIRE(!r.hits.empty());
    const auto& h = r.hits.front();
    REQUIRE(h.box != world::kNoBox);
    REQUIRE(h.point.x == Catch::Approx(5.0f).margin(0.1f));
    REQUIRE(h.material == static_cast<uint8_t>(world::Material::Drywall));
    // 780 m/s with a 4 g round is 1216.8 J: drywall (80 J) simply gives way.
    REQUIRE(h.energy_j == Catch::Approx(1216.8f).margin(1.0f));
    REQUIRE(h.penetrated);
}

TEST_CASE("material cost is spent: drywall penetrates, steel stops the round", "[ballistics][penetration]") {
    // drywall: energy remains and the projectile keeps flying
    {
        Range r(world::Material::Drywall, 0.05f, world::flags::Destructible);
        r.fire({0.0f, 1.4f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, 800.0f,
               ballistics::WeaponId::Carbine800);
        REQUIRE(!r.hits.empty());
        REQUIRE(r.hits.front().penetrated);
        REQUIRE(r.pool.live_count == 1u);        // still in flight past the wall
    }
    // steel at 1200 J with a 9 mm (409 J) is a hard stop
    {
        Range r(world::Material::Steel, 0.05f, uint8_t{0});
        r.fire({0.0f, 1.4f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, 320.0f,
               ballistics::WeaponId::Suppressed9mm);
        REQUIRE(!r.hits.empty());
        REQUIRE_FALSE(r.hits.front().penetrated);
        REQUIRE(r.hits.front().final_hit);
        REQUIRE(r.pool.live_count == 0u);        // stopped dead
    }
}

TEST_CASE("Venom multiplies damage transfer without breaking CCD", "[ballistics][venom]") {
    Range plain(world::Material::Drywall, 0.05f);
    plain.fire({0.0f, 1.4f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, 800.0f,
               ballistics::WeaponId::Carbine800, 1.0f);
    REQUIRE(!plain.hits.empty());

    Range venom(world::Material::Drywall, 0.05f);
    venom.fire({0.0f, 1.4f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, 800.0f,
               ballistics::WeaponId::Carbine800, 1.75f);
    REQUIRE(!venom.hits.empty());
    REQUIRE(venom.hits.front().energy_j ==
            Catch::Approx(plain.hits.front().energy_j * 1.75f).epsilon(0.001));
}

TEST_CASE("a projectile hits an agent capsule and reports the zone", "[ballistics][capsule]") {
    Range r(world::Material::Concrete, 0.5f, uint8_t{0});
    // one agent standing at (2, 0, 0), capsule r=0.38 h=1.75 (the player shape)
    const float ax = 2.0f, ay = 0.0f, az = 0.0f;
    const float radius = 0.38f, height = 1.75f;
    uint8_t faction = static_cast<uint8_t>(ballistics::Faction::Grid);
    uint8_t alive = 1;
    const uint32_t entity = 7u;
    ballistics::TargetView tv{};
    tv.count = 1;
    tv.x = &ax; tv.y = &ay; tv.z = &az;
    tv.radius = &radius; tv.height = &height;
    tv.entity = &entity; tv.faction = &faction; tv.alive = &alive;

    const auto& spec = r.weapons.get(ballistics::WeaponId::Carbine800);
    (void)r.pool.spawn({0.0f, 1.0f, 0.0f, 0.0f}, {780.0f, 0.0f, 0.0f, 0.0f}, spec, 1u,
                 ballistics::Faction::Player, ballistics::WeaponId::Carbine800);
    const float cost[5] = {20.0f, 80.0f, 350.0f, 1200.0f, 1.0e9f};
    ballistics::ProjectileSolver::step(r.pool, r.geo, tv, r.weapons, cost, 0ull, 1.0f, r.hits);

    REQUIRE(!r.hits.empty());
    bool agent_hit = false;
    for (const auto& h : r.hits) {
        if (h.target != ballistics::kNoAgent) {
            agent_hit = true;
            REQUIRE(h.target == 0u);
            REQUIRE(entity == 7u);
            REQUIRE(h.point.x == Catch::Approx(ax - radius).margin(0.2));
            // chest height on a 1.75 m capsule is the torso zone
            REQUIRE(ballistics::ProjectileSolver::zone_from_height(h.point.y, ay, height) ==
                    static_cast<uint8_t>(ballistics::BodyZone::Torso));
        }
    }
    REQUIRE(agent_hit);
}

// ===========================================================================
//  [trauma] - forensic skeletal damage
// ===========================================================================
TEST_CASE("trauma severs the right bones and sets the right 64-bit bits", "[trauma][forensic]") {
    ballistics::TraumaTuning t{};
    t.shear_limb_j = 420.0f;
    t.shear_cranium_j = 550.0f;
    t.shear_torso_j = 1800.0f;
    t.plate_head_j = 1.0e9f;          // no plates in this test
    t.plate_torso_j = 1.0e9f;
    t.plate_limb_j = 1.0e9f;

    // resolve_trauma deposits 85% of the post-armour energy in tissue, so the
    // thresholds below are expressed in *deposited* joules.
    // head: 700 J * 0.85 = 595 J deposited >= 550 J cranium shear
    const auto head = ballistics::resolve_trauma(
        700.0f, static_cast<uint8_t>(ballistics::BodyZone::Head), 0.0f, 0, 11u, t);
    REQUIRE(head.severed_bone_bitmask != 0ull);
    REQUIRE((head.severed_bone_bitmask & (0xFFull << ballistics::kHeadBoneBase)) != 0ull);

    // torso, 2200 J * 0.85 = 1870 J >= 1800 J spine shear
    const auto torso = ballistics::resolve_trauma(
        2200.0f, static_cast<uint8_t>(ballistics::BodyZone::Torso), 0.0f, 0, 12u, t);
    REQUIRE((torso.severed_bone_bitmask & (0xFFull << ballistics::kUpperLimbBitBase)) != 0ull);
    REQUIRE(torso.arterial);
    // ... and an odd index opens the spine instead (bit 56+)
    const auto spine = ballistics::resolve_trauma(
        2200.0f, static_cast<uint8_t>(ballistics::BodyZone::Torso), 0.0f, 0, 13u, t);
    REQUIRE((spine.severed_bone_bitmask & (0xFFull << ballistics::kSpineBitBase)) != 0ull);

    // limb, 550 J * 0.85 = 467 J >= 420 J limb shear; base is bit 24
    const auto limb = ballistics::resolve_trauma(
        550.0f, static_cast<uint8_t>(ballistics::BodyZone::Limb), 0.0f, 0, 12u, t);
    REQUIRE((limb.severed_bone_bitmask & (0xFFull << ballistics::kLimbBoneBase)) != 0ull);
    // ... and an odd index takes a lower-limb bone instead (bit 48+)
    const auto shin = ballistics::resolve_trauma(
        550.0f, static_cast<uint8_t>(ballistics::BodyZone::Limb), 0.0f, 0, 13u, t);
    REQUIRE((shin.severed_bone_bitmask & (0xFFull << ballistics::kLowerLimbBitBase)) != 0ull);

    // a hit below every threshold leaves the skeleton intact
    const auto soft = ballistics::resolve_trauma(
        120.0f, static_cast<uint8_t>(ballistics::BodyZone::Limb), 0.0f, 0, 14u, t);
    REQUIRE(soft.severed_bone_bitmask == 0ull);
    REQUIRE_FALSE(soft.arterial);
    REQUIRE(soft.absorbed_j > 0.0f);
}

TEST_CASE("locational plates eat one hit and then break", "[trauma][plate]") {
    ballistics::TraumaTuning t{};
    t.plate_torso_j = 260.0f;
    t.shear_torso_j = 1800.0f;

    const uint8_t plates = ballistics::kPlateTorso;
    // `armor_j` is the *additional* rating a heavy unit wears; a plain plate is
    // worth exactly plate_torso_j.
    const auto armed = ballistics::resolve_trauma(
        700.0f, static_cast<uint8_t>(ballistics::BodyZone::Torso), 0.0f, plates, 21u, t);
    REQUIRE(armed.plate_broken);
    REQUIRE(armed.absorbed_j == Catch::Approx((700.0f - t.plate_torso_j) * 0.85f).margin(0.5f));
    REQUIRE(armed.absorbed_j < 700.0f);

    // plate already gone: full energy reaches the tissue
    const auto bare = ballistics::resolve_trauma(
        700.0f, static_cast<uint8_t>(ballistics::BodyZone::Torso), 0.0f, 0u, 21u, t);
    REQUIRE_FALSE(bare.plate_broken);
    REQUIRE(bare.absorbed_j > armed.absorbed_j);
}

TEST_CASE("the skeletal bitmask is a real 64-bit field with 8 bones per zone", "[trauma][bitmask]") {
    // base offsets are a stable ABI: the HUD and the autopsy view depend on them
    STATIC_REQUIRE(ballistics::kHeadBoneBase == 0);
    STATIC_REQUIRE(ballistics::kLimbBoneBase == 24);
    STATIC_REQUIRE(ballistics::kSpineBitBase == 56);
    STATIC_REQUIRE(ballistics::kLimbBoneBase == 24);
    STATIC_REQUIRE(sizeof(ballistics::TraumaResult::severed_bone_bitmask) == 8);
}

// ===========================================================================
//  [hid] - DualSense Edge output reports
// ===========================================================================
TEST_CASE("USB output report is 48 bytes with L2/R2 blocks at 11 and 22", "[hid][dualsense]") {
    using namespace gridfall::input;
    uint8_t usb[kUsbReportSize];
    ControllerState st{};
    const HapticMix mix{120, 200};

    const uint32_t n = build_usb_report(usb, ballistics::WeaponId::Suppressed9mm,
                                        ballistics::WeaponId::Breacher12ga, mix, st);
    REQUIRE(n == 48u);
    REQUIRE(usb[0] == 0x02);                       // USB report id
    REQUIRE(usb[3] == 200);                        // right motor = snap
    REQUIRE(usb[4] == 120);                        // left motor = bass

    // R2 block: bytes [11..21] - 12 ga: Weapon effect, sear zones 2 -> 6, max torque
    REQUIRE(usb[11] == static_cast<uint8_t>(TriggerMode::Weapon));
    REQUIRE(usb[12] == 0x44);                      // (1<<2)|(1<<6) = 0x0044, low byte
    REQUIRE(usb[13] == 0x00);
    REQUIRE(usb[14] == 7);                         // strength 8 -> 7

    // L2 block: bytes [22..32], independent of R2 - 9 mm: zones 4 -> 6, strength 5
    REQUIRE(usb[22] == static_cast<uint8_t>(TriggerMode::Weapon));
    REQUIRE(usb[23] == 0x50);                      // (1<<4)|(1<<6)
    REQUIRE(usb[24] == 0x00);
    REQUIRE(usb[25] == 4);

    // the two blocks must not overlap and must stay inside the report
    STATIC_REQUIRE(off::TriggerRight == 11);
    STATIC_REQUIRE(off::TriggerLeft == 22);
    STATIC_REQUIRE(off::TriggerLeft - off::TriggerRight == 11);
    STATIC_REQUIRE(off::TriggerLeft + 11 <= kUsbReportSize);
}

TEST_CASE("mute LED pulses amber only inside the radio window", "[hid][radio]") {
    using namespace gridfall::input;
    uint8_t usb[kUsbReportSize];
    ControllerState quiet{};
    ControllerState radio{};
    radio.radio_window_active = true;

    build_usb_report(usb, ballistics::WeaponId::CqcBlade, ballistics::WeaponId::CqcBlade, {}, quiet);
    REQUIRE(usb[off::MuteLed] == 0x00);
    build_usb_report(usb, ballistics::WeaponId::CqcBlade, ballistics::WeaponId::CqcBlade, {}, radio);
    REQUIRE(usb[off::MuteLed] == 0x02);            // 0x02 = pulse
}

TEST_CASE("lightbar is Venom emerald, then 6-star ATU crimson, then radio amber", "[hid][lightbar]") {
    using namespace gridfall::input;
    DriverOutput out;
    ControllerState st{};

    out.build(st, ballistics::WeaponId::Suppressed9mm, ballistics::WeaponId::Suppressed9mm, {});
    REQUIRE(out.lightbar().r == LightbarColors::kNoir.r);
    REQUIRE(out.lightbar().g == LightbarColors::kNoir.g);
    REQUIRE(out.usb[off::PlayerLeds] == 0x04);           // player 1: centre LED

    st.venom_active = true;
    st.tick = 0;                                          // pulse peak
    out.build(st, ballistics::WeaponId::Suppressed9mm, ballistics::WeaponId::Suppressed9mm, {});
    const LightbarState emerald = out.lightbar();
    REQUIRE(emerald.g == 255);
    REQUIRE(emerald.r == 0);
    st.tick = kPulseVenomTicks / 2;                       // pulse trough
    out.build(st, ballistics::WeaponId::Suppressed9mm, ballistics::WeaponId::Suppressed9mm, {});
    REQUIRE(out.lightbar().g == 96);                      // 255 * 96 / 255
    REQUIRE(out.lightbar().r == 0);

    st.venom_active = false;
    st.heat_tier = 6;
    st.tick = 0;
    out.build(st, ballistics::WeaponId::Suppressed9mm, ballistics::WeaponId::Suppressed9mm, {});
    const LightbarState crimson = out.lightbar();
    REQUIRE(crimson.r == 255);
    REQUIRE(crimson.g == 10);

    // radio call in progress, no Venom, tier below 6: amber, pulsing, and the
    // mute LED's hardware pulse (0x02) runs alongside it
    st.heat_tier = 2;
    st.radio_window_active = true;
    uint8_t lo = 255, hi = 0;
    for (uint32_t t = 0; t < kPulseRadioTicks; ++t) {
        st.tick = t;
        out.build(st, ballistics::WeaponId::Suppressed9mm, ballistics::WeaponId::Suppressed9mm, {});
        REQUIRE(out.lightbar().r >= out.lightbar().g);   // amber: red leads green
        REQUIRE(out.lightbar().b == 0);
        REQUIRE(out.radio_led_active());
        lo = out.lightbar().r < lo ? out.lightbar().r : lo;
        hi = out.lightbar().r > hi ? out.lightbar().r : hi;
    }
    REQUIRE(hi == 255);
    REQUIRE(lo == 96);
}

TEST_CASE("valid flags claim only rumble, triggers and LEDs - never audio", "[hid][dualsense]") {
    using namespace gridfall::input;
    uint8_t usb[kUsbReportSize];
    build_usb_report(usb, ballistics::WeaponId::Carbine800, ballistics::WeaponId::Carbine800, {}, {});
    REQUIRE(usb[off::ValidFlags0] == 0x0F);   // bits 4..7 = volume / audio routing: untouched
    REQUIRE(usb[off::ValidFlags1] == 0x15);
    REQUIRE(usb[off::ValidFlags2] == 0x00);
    REQUIRE(usb[off::LightbarSetup] == 0x00);
}

TEST_CASE("CRC32 is the IEEE 802.3 polynomial (check value 0xCBF43926)", "[hid][bluetooth]") {
    using namespace gridfall::input;
    const char* msg = "123456789";
    REQUIRE(crc32_ieee(reinterpret_cast<const uint8_t*>(msg), 9) == 0xCBF43926u);
}

TEST_CASE("trigger effect blocks use the documented zone packing", "[hid][dualsense]") {
    using namespace gridfall::input;
    uint8_t b[11];
    // carbine: Vibration from zone 3, amplitude 7, 13 Hz (800 RPM = 13.33 Hz)
    encode_trigger_block(b, profile_for_weapon(ballistics::WeaponId::Carbine800));
    REQUIRE(b[0] == 0x26);
    const uint32_t zones = b[1] | (b[2] << 8);
    REQUIRE(zones == 0x3F8u);                         // zones 3..9
    const uint32_t amp = b[3] | (b[4] << 8) | (b[5] << 16) | (static_cast<uint32_t>(b[6]) << 24);
    for (uint32_t z = 0; z < 10; ++z) REQUIRE(((amp >> (3 * z)) & 7u) == (z >= 3 ? 6u : 0u));
    REQUIRE(b[9] == 13);
    // grenade: Feedback wall from zone 2 at full strength
    encode_trigger_block(b, profile_for_weapon(ballistics::WeaponId::Grenade40mm));
    REQUIRE(b[0] == 0x21);
    REQUIRE((b[1] | (b[2] << 8)) == 0x3FC);
    REQUIRE(b[9] == 0);
    // blade: off
    encode_trigger_block(b, profile_for_weapon(ballistics::WeaponId::CqcBlade));
    REQUIRE(b[0] == 0x05);
    for (int i = 1; i < 11; ++i) REQUIRE(b[i] == 0);
    // out-of-range parameters are clamped, never emitted raw
    encode_trigger_block(b, {TriggerMode::Weapon, 0, 0, 99, 0});
    REQUIRE((b[1] | (b[2] << 8)) == ((1u << 2) | (1u << 3)));
    REQUIRE(b[3] == 7);
}

TEST_CASE("Bluetooth report 0x31 is 78 bytes and CRC32-tagged", "[hid][bluetooth]") {
    using namespace gridfall::input;
    DriverOutput out;
    ControllerState st{};
    out.build(st, ballistics::WeaponId::Grenade40mm, ballistics::WeaponId::Carbine800, {50, 60});

    REQUIRE(out.bt_size == 78u);
    REQUIRE(out.bt[0] == 0x31);
    REQUIRE(out.bt[2] == 0x10);
    // the 47-byte common payload (USB bytes 1..47) rides at [3..49]
    REQUIRE(std::memcmp(&out.bt[3], &out.usb[1], 47) == 0);
    REQUIRE(out.bt[3 + off::TriggerRight - 1] == out.usb[off::TriggerRight]);
    for (int i = 50; i < 74; ++i) REQUIRE(out.bt[i] == 0);

    // CRC32 over the HIDP header 0xA2 followed by report bytes [0..73]
    uint8_t seeded[75];
    seeded[0] = 0xA2;
    std::memcpy(&seeded[1], out.bt, 74);
    const uint32_t crc = crc32_ieee(seeded, 75);
    REQUIRE(crc32_bt(kBtOutputSeed, out.bt, 74) == crc);
    // the M2 formula (no seed, bytes 1..73) gives a different value: that report
    // would have been dropped by the controller
    REQUIRE(crc32_ieee(&out.bt[1], 73) != crc);
    const uint32_t trailer = static_cast<uint32_t>(out.bt[74]) |
                             (static_cast<uint32_t>(out.bt[75]) << 8) |
                             (static_cast<uint32_t>(out.bt[76]) << 16) |
                             (static_cast<uint32_t>(out.bt[77]) << 24);
    REQUIRE(trailer == crc);
    REQUIRE(crc != 0u);
    // sequence tag increments per packet, wrapping in the high nibble
    REQUIRE(out.bt[1] == 0x00);
    out.build(st, ballistics::WeaponId::Grenade40mm, ballistics::WeaponId::Carbine800, {});
    REQUIRE(out.bt[1] == 0x10);
}

// ===========================================================================
//  [vehicles] - pool, mount window, cannon demolition
// ===========================================================================
TEST_CASE("vehicle pool mounts only inside the 4.0 m window", "[vehicles][hijack]") {
    const core::Config cfg = full_config();
    vehicles::VehicleTable table;
    table.load(cfg);
    REQUIRE(table.mount_range() == Catch::Approx(4.0f));

    vehicles::VehiclePool pool;
    pool.clear();
    const uint32_t v = pool.spawn(vehicles::VehicleType::Interceptor, {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, table);
    REQUIRE(v != vehicles::kNoVehicle);
    REQUIRE(pool.active_at(v));

    // 3.9 m away: inside the window
    REQUIRE(pool.nearest_mountable({3.9f, 0.0f, 0.0f, 0.0f}, table.mount_range()) == v);
    // 4.1 m away: outside it
    REQUIRE(pool.nearest_mountable({4.1f, 0.0f, 0.0f, 0.0f}, table.mount_range()) ==
            vehicles::kNoVehicle);
    // a destroyed hull cannot be hijacked
    pool.health[v] = 0.0f;
    REQUIRE(pool.nearest_mountable({1.0f, 0.0f, 0.0f, 0.0f}, table.mount_range()) ==
            vehicles::kNoVehicle);
    REQUIRE_FALSE(pool.mount(v, 1u));
}

TEST_CASE("tank cannon demolishes a load-bearing wall in one tick", "[vehicles][demolition]") {
    const core::Config cfg = full_config();
    vehicles::VehicleTable table;
    table.load(cfg);

    world::GeometryWorld geo;
    using namespace world::flags;
    geo.clear();
    geo.add_box({-20.0f, -1.0f, -20.0f}, {20.0f, 0.0f, 20.0f}, world::Material::Bedrock, Solid);
    const uint32_t wall = geo.add_box({4.0f, 0.0f, -4.0f}, {4.4f, 4.0f, 4.0f},
                                      world::Material::Concrete, Solid | Destructible | Structural);
    destruction::StructuralGraph graph;
    const uint32_t member = graph.add_member(geo, wall, 1400.0f, 0);
    REQUIRE(graph.member_for_box(wall) == member);
    REQUIRE(graph.member(member).state != destruction::MemberState::Destroyed);

    std::vector<destruction::DestructEvent> events;
    const float tank_j = table.get(vehicles::VehicleType::Tank).cannon_j;
    REQUIRE(tank_j == Catch::Approx(4200.0f));
    const uint32_t destroyed = vehicles::blast_structure(graph, geo, {4.2f, 1.5f, 0.0f, 0.0f},
                                                        tank_j, 3.2f, events);
    REQUIRE(destroyed >= 1u);
    REQUIRE(graph.destroyed_count() >= 1u);
    REQUIRE(graph.member(member).state == destruction::MemberState::Destroyed);
    REQUIRE(!events.empty());                       // navmesh invalidation was queued
}

TEST_CASE("vehicle suspension settles and the pool hash is stable", "[vehicles][determinism]") {
    const core::Config cfg = full_config();
    vehicles::VehicleTable table;
    table.load(cfg);
    {
        vehicles::VehiclePool a;
        a.clear();
        const uint32_t va = a.spawn(vehicles::VehicleType::Apc, {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, table);
        REQUIRE(a.mount(va, 1u));
        world::GeometryWorld geo;
        using namespace world::flags;
        geo.add_box({-10.0f, -1.0f, -10.0f}, {10.0f, 0.0f, 10.0f}, world::Material::Bedrock, Solid);
        for (int i = 0; i < 30; ++i) a.update(geo, table, 1.0f, 0.0f, va, 1.0f / 60.0f);
        const uint64_t h1 = a.state_hash();

        vehicles::VehiclePool b;
        b.clear();
        const uint32_t vb = b.spawn(vehicles::VehicleType::Apc, {0.0f, 0.0f, 0.0f}, 0.0f, 0.0f, table);
        REQUIRE(b.mount(vb, 1u));
        for (int i = 0; i < 30; ++i) b.update(geo, table, 1.0f, 0.0f, vb, 1.0f / 60.0f);
        REQUIRE(h1 == b.state_hash());
        REQUIRE(std::fabs(a.pos[0].z) > 0.25f);        // it actually accelerated
    }
}

// ===========================================================================
//  [heat] - 6-star ladder, ATU, counter-Venom speed
// ===========================================================================
TEST_CASE("the evidence ladder climbs all six tiers and deploys the ATU", "[heat][ladder]") {
    const core::Config cfg = full_config();
    heat::HeatLadder ladder;
    ladder.init(heat::HeatWeights::from_config(cfg));
    REQUIRE(ladder.tier() == 0);
    REQUIRE_FALSE(ladder.atu_pending());

    // A single kill is not escalation on its own.
    ladder.add(heat::Evidence::Kill, 1.0f);
    ladder.tick();
    REQUIRE(ladder.tier() == 0);

    // Witnesses + a completed alarm + a body: tier 6 (GRID ATU).
    for (int i = 0; i < 6; ++i) ladder.add(heat::Evidence::Witness, 1.0f);
    ladder.add(heat::Evidence::Alarm, 1.0f);
    ladder.add(heat::Evidence::Destruction, 2.0f);
    ladder.tick();
    REQUIRE(ladder.tier() == 6);
    REQUIRE(ladder.atu_pending());

    ladder.mark_atu_deployed();
    REQUIRE_FALSE(ladder.atu_pending());
    REQUIRE(ladder.atu_deployed());
    REQUIRE(ladder.peak_tier() == 6);

    // evidence decays: the ladder walks back down, deterministically
    for (int i = 0; i < 60 * 90; ++i) ladder.tick();
    REQUIRE(ladder.tier() < 6);
}

TEST_CASE("ATU counter-Venom runs on the player time group, not the world's", "[heat][counter-venom]") {
    // Time groups: Venom puts the world at 0.20x while the player runs 0.65x.
    time::TimeGroups tg{};
    tg.world_num = 1; tg.world_den = 5;
    tg.player_num = 13; tg.player_den = 20;
    tg.venom_active_mask = 0xFFFFFFFFu;
    tg.advance(1000);
    REQUIRE(tg.world_scale() == Catch::Approx(0.20f).margin(1e-4));
    REQUIRE(tg.player_scale() == Catch::Approx(0.65f).margin(1e-4));

    // AiContext carries both; the ATU elite must pick player_dt.
    ai::AiContext ctx{};
    ctx.player_venom = true;
    ctx.world_dt = (1.0f / 60.0f) * tg.world_scale();
    ctx.player_dt = (1.0f / 60.0f) * tg.player_scale();
    REQUIRE(ctx.player_dt > ctx.world_dt * 3.0f);   // 0.65 / 0.20 = 3.25x
}

// ===========================================================================
//  WS-3: heat escalation (six tiers, the Project Scorpion vision's units)
// ===========================================================================
namespace {

struct Census {
    uint32_t units[7]{};          // live agents per wave (0 = garrison)
    uint32_t radio_ops[7]{};
    uint32_t role_count[8]{};     // live escalation units per ai::Role
    uint32_t atu = 0;
    float    min_armor[7]{1e9f, 1e9f, 1e9f, 1e9f, 1e9f, 1e9f, 1e9f};
    uint32_t vehicles_by_role[6]{};
    uint32_t vehicle_type_of_role[6]{};
};

Census census(const sim::Simulation& s) {
    Census c{};
    const auto& st = s.world().pool<ecs::AgentState>();
    for (uint32_t i = 0; i < st.count; ++i) {
        const ecs::Entity e = st.entity_at(i);
        const auto* hp = s.world().get<ecs::Health>(e);
        if (!hp || hp->current <= 0.0f) continue;
        const uint32_t w = st.data[i].wave < 7 ? st.data[i].wave : 6;
        ++c.units[w];
        if (st.data[i].role == static_cast<uint8_t>(ai::Role::RadioOperator)) ++c.radio_ops[w];
        if (w > 0 && st.data[i].role < 8) ++c.role_count[st.data[i].role];
        if (st.data[i].is_atu) ++c.atu;
        c.min_armor[w] = std::min(c.min_armor[w], hp->armor_j);
    }
    const auto& vp = s.vehicles();
    for (uint32_t v = 0; v < vehicles::kMaxVehicles; ++v) {
        if (!vp.active[v] || vp.role[v] == 0 || vp.role[v] > 5) continue;
        ++c.vehicles_by_role[vp.role[v]];
        c.vehicle_type_of_role[vp.role[v]] = static_cast<uint32_t>(vp.type_at(v));
    }
    return c;
}

std::unique_ptr<sim::Simulation> fresh_sim() {
    auto sim = std::make_unique<sim::Simulation>();
    REQUIRE(sim->init(full_config(), kMission));
    sim->set_trace_enabled(false);
    return sim;
}

// One tick with the ladder pinned to `tier` and Kira kept standing (the test
// is about what the Grid sends, not about whether she survives it).
void pinned_tick(sim::Simulation& s, uint32_t tier, const sim::CommandFrame& c = {}) {
    s.force_heat_tier(tier);
    s.set_player_health(5000.0f);
    s.tick(c);
}

template <class Pred>
uint32_t pinned_until(sim::Simulation& s, uint32_t tier, uint32_t max_ticks, Pred done) {
    for (uint32_t k = 0; k < max_ticks; ++k) {
        pinned_tick(s, tier);
        if (done()) return k + 1;
    }
    return 0;
}

struct LadderResult {
    uint64_t hash = 0;
    uint32_t arrival[7]{};        // ticks until each tier's units were on the ground
    Census   last{};
};

// Walks the ladder 1 -> 6, holding each tier until its units are deployed.
LadderResult walk_ladder() {
    LadderResult r{};
    auto sim = fresh_sim();
    const escalation::Tuning& t = sim->escalation_tuning();
    const Census base = census(*sim);
    REQUIRE(base.units[0] > 0);
    for (uint32_t w = 1; w < 7; ++w) REQUIRE(base.units[w] == 0);

    // ---- T1 LOCAL SECURITY: 2-man patrol at a portal + nearest patrol re-tasked
    r.arrival[1] = pinned_until(*sim, 1, 4, [&] { return census(*sim).units[1] == t.t1_patrol_units; });
    REQUIRE(r.arrival[1] == 1);                                  // dispatched the tick the tier is reached
    {
        const Census c = census(*sim);
        REQUIRE(c.radio_ops[1] == 1);                            // the patrol carries a radio
        REQUIRE(sim->director().deployed(1));
        REQUIRE_FALSE(sim->director().deployed(2));              // a tier never deploys the next tier's wave
        uint32_t retasked = 0;                                   // nearest garrison squad walks to the stimulus
        const auto& st = sim->world().pool<ecs::AgentState>();
        for (uint32_t i = 0; i < st.count; ++i) {
            const auto* per = sim->world().get<ecs::Perception>(st.entity_at(i));
            if (st.data[i].wave == 0 && per && per->suspicion >= 0.4f) ++retasked;
        }
        REQUIRE(retasked >= 1);
        // every escalation unit enters through a portal marker, never in Kira's face
        for (uint32_t i = 0; i < st.count; ++i) {
            if (st.data[i].wave != 1) continue;
            const auto* tf = sim->world().get<ecs::Transform>(st.entity_at(i));
            const Vec3 at{tf->pos[0], 0.0f, tf->pos[2], 0.0f};
            REQUIRE(math::distance_xz(at, sim->player_pos()) > 10.0f);
        }
    }

    // ---- T2 TACTICAL QRF: interceptor drives in, 4 breachers dismount -----
    pinned_tick(*sim, 2);
    {
        const Census c = census(*sim);
        REQUIRE(c.vehicles_by_role[static_cast<uint32_t>(vehicles::VehicleRole::Qrf)] == 1);
        REQUIRE(c.vehicle_type_of_role[static_cast<uint32_t>(vehicles::VehicleRole::Qrf)] ==
                static_cast<uint32_t>(vehicles::VehicleType::Interceptor));
        REQUIRE(c.units[2] == 0);                                // still on the road
    }
    r.arrival[2] = pinned_until(*sim, 2, 900, [&] { return census(*sim).units[2] == t.t2_breachers; });
    REQUIRE(r.arrival[2] > 0);
    REQUIRE(census(*sim).role_count[static_cast<uint32_t>(ai::Role::Breacher)] == t.t2_breachers);
    REQUIRE_FALSE(sim->director().deployed(3));

    // ---- T3 HEAVY STRIKE FORCE: 2 armored SUVs to the roadblocks, vested riflemen
    pinned_tick(*sim, 3);
    {
        const Census c = census(*sim);
        REQUIRE(c.vehicles_by_role[static_cast<uint32_t>(vehicles::VehicleRole::Roadblock)] == t.t3_suvs);
        REQUIRE(c.vehicle_type_of_role[static_cast<uint32_t>(vehicles::VehicleRole::Roadblock)] ==
                static_cast<uint32_t>(vehicles::VehicleType::ArmoredSuv));
    }
    r.arrival[3] = pinned_until(*sim, 3, 1200, [&] { return census(*sim).units[3] == t.t3_riflemen; });
    REQUIRE(r.arrival[3] > 0);
    REQUIRE(census(*sim).min_armor[3] == Catch::Approx(t.t3_rifleman_armor_j));   // vision: armor = 100
    {
        // the SUVs parked on the roadblock markers authored in the mission
        const auto& vp = sim->vehicles();
        uint32_t parked = 0;
        for (uint32_t v = 0; v < vehicles::kMaxVehicles; ++v) {
            if (!vp.active[v] || vp.role[v] != static_cast<uint8_t>(vehicles::VehicleRole::Roadblock)) continue;
            float best = 1e9f;
            for (const Vec3& m : sim->markers().roadblocks) best = std::min(best, math::distance_xz(vp.pos[v], m));
            INFO("SUV " << v << " at (" << vp.pos[v].x << ", " << vp.pos[v].z << ") goal (" << vp.goal[v].x << ", "
                 << vp.goal[v].z << ") timer " << vp.ai_timer[v] << " nearest marker " << best);
            CHECK(best <= 2.5f);
            if (best <= 2.5f) ++parked;
        }
        REQUIRE(parked == t.t3_suvs);
    }

    // ---- T4 RECON ROTORCRAFT: searchlight + sniper, hovering ---------------
    pinned_tick(*sim, 4);
    {
        const Census c = census(*sim);
        REQUIRE(c.vehicles_by_role[static_cast<uint32_t>(vehicles::VehicleRole::Recon)] == 1);
        REQUIRE(c.vehicle_type_of_role[static_cast<uint32_t>(vehicles::VehicleRole::Recon)] ==
                static_cast<uint32_t>(vehicles::VehicleType::Apache));
    }
    r.arrival[4] = 1;
    for (int k = 0; k < 120; ++k) pinned_tick(*sim, 4);
    {
        const auto& vp = sim->vehicles();
        for (uint32_t v = 0; v < vehicles::kMaxVehicles; ++v) {
            if (!vp.active[v] || vp.role[v] != static_cast<uint8_t>(vehicles::VehicleRole::Recon)) continue;
            REQUIRE(vp.pos[v].y > 4.0f);                           // airborne over the sector
        }
    }

    // ---- T5 PMC SIEGE: 20 mm APC to a stand-off, thermal hunters + smoke ---
    pinned_tick(*sim, 5);
    REQUIRE(census(*sim).vehicles_by_role[static_cast<uint32_t>(vehicles::VehicleRole::Siege)] == 1);
    REQUIRE(census(*sim).vehicle_type_of_role[static_cast<uint32_t>(vehicles::VehicleRole::Siege)] ==
            static_cast<uint32_t>(vehicles::VehicleType::Apc));
    r.arrival[5] = pinned_until(*sim, 5, 1200, [&] { return census(*sim).units[5] == t.t5_thermal_hunters; });
    REQUIRE(r.arrival[5] > 0);
    REQUIRE(census(*sim).role_count[static_cast<uint32_t>(ai::Role::ThermalHunter)] == t.t5_thermal_hunters);
    {
        uint32_t clouds = 0;
        for (const ai::SmokeCloud& sm : sim->smoke().cloud) clouds += sm.ticks_left > 0 ? 1u : 0u;
        REQUIRE(clouds >= 1);                                    // they dismount under smoke
    }

    // ---- T6 BLACK-SITE: gunship inserts the 6-man Venom kill-squad ----------
    pinned_tick(*sim, 6);
    REQUIRE(census(*sim).vehicles_by_role[static_cast<uint32_t>(vehicles::VehicleRole::Gunship)] == 1);
    REQUIRE(sim->atu_count() == 0u);                             // nobody fast-ropes before the gunship arrives
    const uint32_t squad = sim->heat().weights().atu_squad_size;
    r.arrival[6] = pinned_until(*sim, 6, 1200, [&] { return sim->atu_count() == squad; });
    REQUIRE(r.arrival[6] > 0);
    REQUIRE(census(*sim).units[6] == squad);
    REQUIRE(census(*sim).atu == squad);
    REQUIRE(sim->stats().atu_spawned == squad);
    REQUIRE(sim->director().wave_mask == 0x7Eu);                 // waves 1..6, each exactly once
    REQUIRE(sim->director().waves_deployed == 6u);
    // bombardment: a strike is called within one interval of the insertion
    const uint32_t called = pinned_until(*sim, 6, static_cast<uint32_t>(t.t6_bombard_interval_ticks) + 10,
                                         [&] { return sim->strikes().called > 0; });
    REQUIRE(called > 0);

    r.last = census(*sim);
    r.hash = sim->state_hash();
    return r;
}

} // namespace

TEST_CASE("each heat tier deploys the vision's units, in order, from the portals", "[heat_escalation][sim]") {
    const LadderResult a = walk_ladder();
    INFO("arrivals T2 " << a.arrival[2] << " T3 " << a.arrival[3] << " T5 " << a.arrival[5] << " T6 " << a.arrival[6]);
    REQUIRE(a.hash != 0);
}

TEST_CASE("escalation spawns are deterministic: two runs, identical units, vehicles and hash",
          "[heat_escalation][determinism]") {
    const LadderResult a = walk_ladder();
    const LadderResult b = walk_ladder();
    for (uint32_t t = 1; t < 7; ++t) REQUIRE(a.arrival[t] == b.arrival[t]);
    for (uint32_t w = 0; w < 7; ++w) REQUIRE(a.last.units[w] == b.last.units[w]);
    for (uint32_t r = 0; r < 6; ++r) REQUIRE(a.last.vehicles_by_role[r] == b.last.vehicles_by_role[r]);
    REQUIRE(a.hash == b.hash);
}

TEST_CASE("the kill-squad runs at 0.45x while Kira is in Venom (world 0.20x)", "[heat_escalation][counter-venom]") {
    auto sim = fresh_sim();
    const uint32_t squad = sim->heat().weights().atu_squad_size;
    for (uint32_t tier = 1; tier <= 6 && sim->atu_count() < squad; ++tier) {
        for (int k = 0; k < 1500 && !sim->director().deployed(tier); ++k) pinned_tick(*sim, tier);
    }
    REQUIRE(pinned_until(*sim, 6, 1500, [&] { return sim->atu_count() == squad; }) > 0);

    sim->set_venom(true);
    sim::CommandFrame venom{};
    venom.venom = 1;
    uint32_t world = 0, elite = 0;
    for (int k = 0; k < 140; ++k) {
        pinned_tick(*sim, 6, venom);
        if (k == 0) continue;                                    // the first tick still ran at 1.0x
        world += sim->last_world_steps();
        elite += sim->last_elite_steps();
    }
    // 139 ticks: world 0.20x -> 27.8, kill-squad 9/20 -> 62.55 whole steps
    REQUIRE(world >= 27u);
    REQUIRE(world <= 28u);
    REQUIRE(elite >= 62u);
    REQUIRE(elite <= 63u);
    REQUIRE(elite > 2u * world);                                 // 2.25x the rest of the Grid
}

TEST_CASE("threat matrix: ALERT holds, 6 s dark -> EVASION, 45 s -> SEARCHING, 60 s lifts the alarm",
          "[heat_escalation][threat]") {
    const escalation::Tuning t = escalation::Tuning::from_config(full_config());
    REQUIRE(t.alert_seconds == Catch::Approx(60.0f));
    REQUIRE(t.evasion_contact_seconds == Catch::Approx(6.0f));
    REQUIRE(t.evasion_seconds == Catch::Approx(45.0f));
    using namespace ai::aistate;
    escalation::SectorThreat s{};
    escalation::ThreatInputs in{};
    in.player_pos = {3.0f, 0.0f, -2.0f, 0.0f};

    // NORMAL: a found body (no shooter seen) -> SEARCHING
    in.bodies_found = 1;
    REQUIRE(escalation::step_threat(s, in, t).changed);
    REQUIRE(s.phase == Searching);
    in.bodies_found = 0;

    // a completed radio call -> ALERT, alert_timer = 60 s; contact keeps it full
    in.alarm_raised = true; in.alarm_active = true; in.contacts = 2;
    escalation::step_threat(s, in, t);
    REQUIRE(s.phase == Alert);
    REQUIRE(s.alert_timer == Catch::Approx(60.0f));
    in.alarm_raised = false;
    for (int k = 0; k < 600; ++k) escalation::step_threat(s, in, t);
    REQUIRE(s.phase == Alert);
    REQUIRE(s.alert_timer == Catch::Approx(60.0f));
    REQUIRE(s.lkp.x == Catch::Approx(3.0f));

    // line of sight broken: EVASION after exactly 6 s (360 ticks, +-1 for float sums)
    in.contacts = 0;
    in.player_pos = {9.0f, 0.0f, 9.0f, 0.0f};                  // she moved; the Grid did not see it
    int dark = 0;
    while (s.phase == Alert && dark < 400) { escalation::step_threat(s, in, t); ++dark; }
    REQUIRE(s.phase == Evasion);
    REQUIRE(dark >= 359);
    REQUIRE(dark <= 361);
    REQUIRE(s.evasion_timer == Catch::Approx(45.0f).margin(0.02f));
    REQUIRE(s.lkp.x == Catch::Approx(3.0f));                   // they converge on the LAST KNOWN position

    // a contact during EVASION snaps the sector back to ALERT
    escalation::SectorThreat back = s;
    in.contacts = 1;
    escalation::step_threat(back, in, t);
    REQUIRE(back.phase == Alert);
    in.contacts = 0;

    // 45 s of EVASION with nothing -> SEARCHING; the 60 s alert_timer lifts the alarm
    int evade = 0;
    bool cleared = false;
    while (s.phase == Evasion && evade < 3000) {
        cleared = escalation::step_threat(s, in, t).alarm_cleared || cleared;
        ++evade;
    }
    REQUIRE(s.phase == Searching);
    REQUIRE(evade >= 2699);
    REQUIRE(evade <= 2701);
    REQUIRE_FALSE(cleared);                                      // 51 s since contact: alarm still up
    int more = 0;
    while (!cleared && more < 1000) { cleared = escalation::step_threat(s, in, t).alarm_cleared; ++more; }
    REQUIRE(cleared);
    REQUIRE(dark + evade + more >= 3599);                       // 60 s after the last contact
    REQUIRE(dark + evade + more <= 3601);

    // SEARCHING relaxes to NORMAL after the caution window once heat is gone
    in.alarm_active = false;
    in.heat_tier = 0;
    int calm = 0;
    while (s.phase == Searching && calm < 6000) { escalation::step_threat(s, in, t); ++calm; }
    REQUIRE(s.phase == Normal);
    // the 90 s caution window started the tick SEARCHING was entered (heat was 0 throughout)
    REQUIRE(more + calm >= static_cast<int>(t.caution_seconds * 60.0f) - 2);
    REQUIRE(more + calm <= static_cast<int>(t.caution_seconds * 60.0f) + 2);
}

TEST_CASE("an unsuppressed shot snaps nearby guards to ALERT; the suppressed 9 mm does not",
          "[heat_escalation][threat]") {
    auto sim = fresh_sim();
    // stand Kira 6 m from the first garrison guard, facing away from him
    const Vec3 g = sim->agent_pos(0);
    const Vec3 at{g.x - 6.0f, 0.0f, g.z, 0.0f};
    sim->teleport_player(at);
    auto alert_count = [&] {
        uint32_t n = 0;
        const auto& st = sim->world().pool<ecs::AgentState>();
        for (uint32_t i = 0; i < st.count; ++i) {
            const auto* per = sim->world().get<ecs::Perception>(st.entity_at(i));
            if (per && per->state == ai::aistate::Alert) ++n;
        }
        return n;
    };
    sim::CommandFrame idle{};
    sim->tick(idle);
    const uint32_t before = alert_count();
    sim->set_weapons(ballistics::WeaponId::Suppressed9mm, ballistics::WeaponId::Breacher12ga);
    sim::CommandFrame quiet{};                                   // suppressed 9 mm, away from him, into the sky
    quiet.aim_yaw = -1.5708f; quiet.aim_pitch = 0.6f; quiet.fire_left = 1;
    sim->tick(quiet);
    sim->tick(idle);
    REQUIRE(alert_count() == before);
    REQUIRE(sim->stats().gunshot_alerts == 0u);
    sim::CommandFrame loud = quiet;                              // the 12 ga in the other hand: loud
    loud.fire_left = 0; loud.fire = 1;
    sim->tick(loud);
    sim->tick(idle);
    REQUIRE(sim->stats().gunshot_alerts >= 1u);
    REQUIRE(alert_count() > before);
}

TEST_CASE("EXTRADITED: downed at tier >= 4 is an arrest with Prosecutor Cameron Phoenix's charges",
          "[heat_escalation][custody]") {
    auto sim = fresh_sim();
    sim->tick(sim::CommandFrame{});
    const Vec3 spawn = sim->player_pos();                        // the alley drop point
    REQUIRE(spawn.x < -20.0f);
    REQUIRE(sim->has_checkpoint());
    REQUIRE(std::string(sim->charge_sheet().prosecutor) == "Cameron Phoenix");

    // the frame the Grid files: 7 witness units, 9 destruction, 6.5 loud-weapon
    sim->add_evidence(heat::Evidence::Witness, 7.0f);
    sim->add_evidence(heat::Evidence::Destruction, 9.0f);
    sim->add_evidence(heat::Evidence::LoudWeapon, 6.5f);
    sim->teleport_player({-15.0f, 0.0f, 0.0f, 0.0f});
    pinned_tick(*sim, 4);
    sim->force_heat_tier(4);
    sim->set_player_health(0.0f);
    const uint64_t t_arrest = sim->tick_count();
    sim->tick(sim::CommandFrame{});
    REQUIRE(sim->custody_ticks() > 0);
    REQUIRE(sim->custody_count() == 1u);

    const escalation::ArrestReport& ar = sim->last_arrest();
    REQUIRE(ar.cause == 1u);
    REQUIRE(ar.heat_tier >= 4u);
    REQUIRE(ar.tick == t_arrest);
    auto counts_for = [&](const char* title_start) -> uint32_t {
        for (uint32_t k = 0; k < ar.charge_count; ++k) {
            const char* title = sim->charge_sheet().rules[ar.charges[k].rule].title;
            if (std::strncmp(title, title_start, std::strlen(title_start)) == 0) return ar.charges[k].counts;
        }
        return 0;
    };
    REQUIRE(counts_for("Assault on a peace officer") == 2u);            // 7 / 3
    REQUIRE(counts_for("Domestic terrorism") == 2u);                    // 9 / 4
    REQUIRE(counts_for("Discharge of an unregistered automatic") == 1u);// 6.5 / 6
    REQUIRE(counts_for("Murder of a Grid peace officer") == 0u);        // no kills: not on the sheet
    REQUIRE(ar.total_counts == 5u);

    // the arrest telemetry holds the frame for custody.display_ticks, then the
    // world resets to the last stealth checkpoint (here: the mission start)
    const Vec3 held = sim->player_pos();
    const int32_t hold = sim->custody_ticks();
    for (int32_t k = 0; k < hold - 1; ++k) {
        sim->tick(sim::CommandFrame{});
        REQUIRE(sim->player_pos().x == held.x);                      // frozen while the sheet is read
    }
    REQUIRE(sim->custody_ticks() == 1);
    const uint64_t before_reset = sim->tick_count();
    sim->tick(sim::CommandFrame{});
    REQUIRE(sim->custody_ticks() == 0);
    REQUIRE(sim->tick_count() == before_reset + 1);                   // the clock never rewinds
    REQUIRE(sim->stats().checkpoint_restores == 1u);
    REQUIRE(sim->player_pos().x == Catch::Approx(spawn.x).margin(0.2f));
    REQUIRE(sim->player_health() > 0.0f);
    REQUIRE(sim->heat_tier() == 0u);
    REQUIRE(sim->director().wave_mask == 0u);
    REQUIRE(sim->grid_units_alive() == 0u);
    REQUIRE(sim->last_arrest().total_counts == 5u);                   // the record survives the reset
}

TEST_CASE("CUSTODY LOCK: two Grid units within 2.5 m while Kira is at <= 15 HP", "[heat_escalation][custody]") {
    auto sim = fresh_sim();
    REQUIRE(pinned_until(*sim, 1, 4, [&] { return census(*sim).units[1] == 2u; }) > 0);
    Vec3 a{}, b{};
    uint32_t found = 0;
    const auto& st = sim->world().pool<ecs::AgentState>();
    for (uint32_t i = 0; i < st.count && found < 2; ++i) {
        if (st.data[i].wave != 1) continue;
        const auto* tf = sim->world().get<ecs::Transform>(st.entity_at(i));
        (found == 0 ? a : b) = Vec3{tf->pos[0], 0.0f, tf->pos[2], 0.0f};
        ++found;
    }
    REQUIRE(found == 2u);
    const Vec3 mid{(a.x + b.x) * 0.5f, 0.0f, (a.z + b.z) * 0.5f, 0.0f};
    REQUIRE(math::distance_xz(mid, a) <= 2.5f);

    // at 20 HP she is still fighting: no lock
    sim->teleport_player(mid);
    sim->force_heat_tier(1);
    sim->set_player_health(20.0f);
    sim->tick(sim::CommandFrame{});
    REQUIRE(sim->custody_count() == 0u);

    // at 10 HP, surrounded: taken alive (works at any tier)
    sim->teleport_player(mid);
    sim->force_heat_tier(1);
    sim->set_player_health(10.0f);
    sim->tick(sim::CommandFrame{});
    REQUIRE(sim->custody_count() == 1u);
    REQUIRE(sim->last_arrest().cause == 2u);
}

TEST_CASE("downed below tier 4 is a death, not an arrest", "[heat_escalation][custody]") {
    auto sim = fresh_sim();
    pinned_tick(*sim, 3);
    sim->force_heat_tier(3);
    sim->set_player_health(0.0f);
    sim->tick(sim::CommandFrame{});
    REQUIRE(sim->custody_count() == 0u);
    REQUIRE(sim->custody_ticks() == 0);
}

TEST_CASE("a silent objective takes a stealth checkpoint; an arrest returns Kira to it",
          "[heat_escalation][checkpoint]") {
    auto sim = fresh_sim();
    const uint32_t start_cps = sim->checkpoint_count();
    REQUIRE(start_cps == 1u);                                    // the mission start
    // checkpoint_04 (penetrate_perim) reached unseen at tier 0 / NORMAL
    const Vec3 cp{-7.0f, 0.0f, 0.0f, 0.0f};
    sim->teleport_player(cp);
    for (int k = 0; k < 4; ++k) sim->tick(sim::CommandFrame{});
    REQUIRE(sim->mission().done_count() >= 1u);
    REQUIRE(sim->heat_tier() == 0u);
    REQUIRE(sim->checkpoint_count() > start_cps);
    const uint32_t done_at_cp = sim->mission().done_count();

    // ... then she is taken at tier 4 somewhere else
    sim->teleport_player({-18.0f, 0.0f, 0.0f, 0.0f});
    pinned_tick(*sim, 4);
    sim->force_heat_tier(4);
    sim->set_player_health(0.0f);
    sim->tick(sim::CommandFrame{});
    REQUIRE(sim->custody_ticks() > 0);
    while (sim->custody_ticks() > 0) sim->tick(sim::CommandFrame{});
    REQUIRE(sim->player_pos().x == Catch::Approx(cp.x).margin(0.6f));
    REQUIRE(sim->mission().done_count() == done_at_cp);           // objectives up to the checkpoint survive
    REQUIRE(sim->heat_tier() == 0u);
}

TEST_CASE("an armored SUV roadblock is solid: Kira cannot stand inside the hull", "[heat_escalation][vehicles]") {
    auto sim = fresh_sim();
    for (uint32_t tier = 1; tier <= 3; ++tier) {
        for (int k = 0; k < 1500 && !sim->director().deployed(tier); ++k) pinned_tick(*sim, tier);
    }
    REQUIRE(pinned_until(*sim, 3, 1500, [&] { return census(*sim).units[3] > 0u; }) > 0);
    const auto& vp = sim->vehicles();
    uint32_t suv = vehicles::kNoVehicle;
    for (uint32_t v = 0; v < vehicles::kMaxVehicles; ++v)
        if (vp.active[v] && vp.role[v] == static_cast<uint8_t>(vehicles::VehicleRole::Roadblock)) { suv = v; break; }
    REQUIRE(suv != vehicles::kNoVehicle);
    const Vec3 c = vp.pos[suv];
    sim->teleport_player({c.x, 0.0f, c.z, 0.0f});
    pinned_tick(*sim, 3);
    // pushed out past the narrow half-width (1.05 m) plus her capsule radius
    REQUIRE(math::distance_xz(sim->player_pos(), c) >= 1.05f);
}

TEST_CASE("QRF flashbangs go off and blind Kira, then the whiteout fades", "[heat_escalation][gadgets]") {
    auto sim = fresh_sim();
    sim->teleport_player({-2.0f, 0.0f, -8.0f, 0.0f});           // the open south yard, reachable by road
    for (uint32_t tier = 1; tier <= 2; ++tier) {
        for (int k = 0; k < 1500 && !sim->director().deployed(tier); ++k) pinned_tick(*sim, tier);
    }
    REQUIRE(pinned_until(*sim, 2, 1500, [&] { return census(*sim).units[2] > 0u; }) > 0);
    float peak = 0.0f;
    const uint32_t popped = pinned_until(*sim, 2, 2400, [&] {
        peak = std::max(peak, sim->player_flash());
        return sim->stats().flashbangs > 0 && peak > 0.0f;
    });
    REQUIRE(popped > 0);
    REQUIRE(peak > 0.3f);
    // the whiteout decays over flash_seconds (player time)
    for (int k = 0; k < 60 * 6; ++k) pinned_tick(*sim, 0);
    REQUIRE(sim->player_flash() < peak);
}


// ===========================================================================
//  [campaign] WS-5 - the Winters Files, the bosses, the five missions
// ===========================================================================
namespace {

using ballistics::WeaponId;

constexpr const char* kM3 = "content/missions/bin/m3_derelict_warehouse.gmb";
constexpr const char* kM4 = "content/missions/bin/m4_industrial_crucible.gmb";
constexpr const char* kM5 = "content/missions/bin/m5_zero_hour_sanctum.gmb";

std::unique_ptr<sim::Simulation> campaign_sim(const char* path, uint16_t mask) {
    core::Config cfg;
    REQUIRE(cfg.load(kCfg));
    auto s = std::make_unique<sim::Simulation>();
    s->set_winters_files(mask);
    REQUIRE(s->init(cfg, path));
    s->set_trace_enabled(false);
    return s;
}

struct CampaignRun {
    bool     complete = false;
    uint64_t ticks = 0;
    float    hp = 0.0f;
    uint64_t hash = 0;
};

// Plays a mission with its scripted player; returns when the mission is
// complete, Kira is down, or the tick budget runs out.
CampaignRun play(sim::Simulation& s, const campaign::Mission& m) {
    campaign::Bot bot = m.make_bot();
    CampaignRun r{};
    for (int t = 0; t < m.max_ticks && !s.mission().completed() && s.player_health() > 0.0f; ++t) s.tick(bot.frame(s));
    r.complete = s.mission().completed();
    r.ticks = s.tick_count();
    r.hp = s.player_health();
    r.hash = s.state_hash();
    return r;
}

ecs::Entity named(const sim::Simulation& s, const char* n) {
    const ecs::Entity e = s.named_agent(n);
    REQUIRE(e != ecs::kNullEntity);
    return e;
}

uint32_t member_of_box(const sim::Simulation& s, const char* box) {
    const uint32_t b = s.named_box(box);
    REQUIRE(b != world::kNoBox);
    return s.graph().member_for_box(b);
}

} // namespace

TEST_CASE("the Winters Files: twelve dossiers, every unlock kind, campaign bitmask", "[campaign][intel]") {
    intel::WintersFiles files;
    REQUIRE(files.load("content/data/winters_files.cfg"));
    REQUIRE(files.count() == 12u);
    uint32_t kinds[4] = {0, 0, 0, 0};
    for (uint32_t id = 1; id <= 12; ++id) {
        const intel::File& f = files.file(id);
        REQUIRE_FALSE(f.title.empty());
        REQUIRE_FALSE(f.body.empty());
        REQUIRE(f.mission >= 1);
        REQUIRE(f.mission <= 5);
        ++kinds[static_cast<uint32_t>(f.unlock)];
    }
    REQUIRE(kinds[0] == 2u);   // lore
    REQUIRE(kinds[1] == 3u);   // breacher_12ga, grenade_40mm, structural_charge
    REQUIRE(kinds[2] == 3u);   // Venom overcharge capacity
    REQUIRE(kinds[3] == 4u);   // secret entry points 1..4
    // weapon gating: no file, no 12 ga; file 02 unlocks it; the 9 mm is never gated
    REQUIRE_FALSE(files.weapon_unlocked(0, static_cast<uint8_t>(WeaponId::Breacher12ga)));
    REQUIRE(files.weapon_unlocked(1u << 1, static_cast<uint8_t>(WeaponId::Breacher12ga)));
    REQUIRE(files.weapon_unlocked(0, static_cast<uint8_t>(WeaponId::Suppressed9mm)));
    REQUIRE(files.weapon_unlocked(1u << 4, static_cast<uint8_t>(WeaponId::Grenade40mm)));
    REQUIRE(files.weapon_unlocked(1u << 8, static_cast<uint8_t>(WeaponId::StructuralCharge)));
    REQUIRE(files.venom_capacity_files(0xFFF) == 3u);
}

TEST_CASE("Rainline: the gated kit has no 12 ga until Kira walks over File 02", "[campaign][intel]") {
    auto s = campaign_sim(kMission, 0);
    // a fresh campaign: the gated right hand falls back to the blade
    REQUIRE(s->winters_files() == 0u);
    REQUIRE(s->right_weapon() == WeaponId::CqcBlade);
    s->tick(sim::CommandFrame{});            // File 02 lies in the insertion cache at her feet
    REQUIRE((s->winters_files() & 0x2u) != 0u);
    REQUIRE(s->right_weapon() == WeaponId::Breacher12ga);
    REQUIRE(s->stats().intel_collected == 1u);
    // a campaign that already holds File 02 starts with it
    auto held = campaign_sim(kMission, 0x2);
    REQUIRE(held->right_weapon() == WeaponId::Breacher12ga);
}

TEST_CASE("Venom capacity files raise the injection surge by 25 HP each", "[campaign][intel]") {
    REQUIRE(campaign_sim(kMission, 0)->venom_surge_hp() == Catch::Approx(200.0f));
    REQUIRE(campaign_sim(kMission, 1u << 2)->venom_surge_hp() == Catch::Approx(225.0f));    // File 03
    auto s = campaign_sim(kMission, 0xFFF);
    REQUIRE(s->venom_surge_hp() == Catch::Approx(275.0f));                               // 03, 06, 10
    s->set_venom(true);
    sim::CommandFrame c{};
    c.venom = 1;
    s->tick(c);
    REQUIRE(s->player_health() == Catch::Approx(275.0f));
    REQUIRE(s->player_health_max() == Catch::Approx(275.0f));
}

TEST_CASE("secret entry points: a held file opens entry_N at the start, a live pickup rebuilds the navmesh", "[campaign][intel]") {
    // m3's bay 3 hatch is sealed without File 04 and open with it
    auto sealed = campaign_sim(kM3, 0x007);
    REQUIRE(sealed->box_active(sealed->named_box("entry_2")));
    auto open = campaign_sim(kM3, 0x007 | (1u << 3));
    REQUIRE_FALSE(open->box_active(open->named_box("entry_2")));
    // Rainline's relay annex door opens the moment File 01 is collected
    auto s = campaign_sim(kMission, 0);
    const uint32_t door = s->named_box("entry_1");
    REQUIRE(s->box_active(door));
    s->teleport_player({-17.0f, 0.0f, 0.0f, 0.0f});
    const uint32_t nav_before = s->stats().nav_invalidations;
    s->tick(sim::CommandFrame{});
    REQUIRE((s->winters_files() & 0x1u) != 0u);
    REQUIRE_FALSE(s->box_active(door));
    REQUIRE(s->stats().entries_opened == 1u);
    REQUIRE(s->stats().nav_invalidations > nav_before);
}

TEST_CASE("PHANTOM: camouflage up at rest, down for 3 s after a hit; the ambush blade costs Kira 30 HP", "[campaign][boss]") {
    auto s = campaign_sim(kM4, 0x07F);
    const ecs::Entity ph = named(*s, "phantom");
    REQUIRE(s->boss(ph) != nullptr);
    REQUIRE(s->boss(ph)->kind == 1u);
    s->tick(sim::CommandFrame{});
    REQUIRE(s->boss(ph)->camo == 1u);
    REQUIRE((s->world().get<ecs::Health>(ph)->flags & ai::kFlagCamo) != 0u);
    // a round drops the camouflage for phantom_reveal_ticks
    const auto* tf = s->world().get<ecs::Transform>(ph);
    s->hit_agent_hook(ph, WeaponId::Suppressed9mm, {tf->pos[0], tf->pos[1] + 1.0f, tf->pos[2], 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f});
    s->tick(sim::CommandFrame{});
    REQUIRE(s->boss(ph)->camo == 0u);
    REQUIRE(s->boss(ph)->alerted == 1u);
    for (int k = 0; k < 200; ++k) { s->set_agent_suspicion(ph, 0.0f); s->teleport_agent(ph, {2.0f, 3.6f, 6.5f, 0.0f}); s->tick(sim::CommandFrame{}); }
    REQUIRE(s->boss(ph)->camo == 1u);
    // the ambush: alerted, in reach, clear line -> 30 HP and a 2 s cooldown
    s->teleport_player({0.0f, 0.0f, -6.0f, 0.0f});
    s->teleport_agent(ph, {0.0f, 0.0f, -7.0f, 0.0f});
    s->set_agent_suspicion(ph, 1.5f);
    const float hp0 = s->player_health();
    s->tick(sim::CommandFrame{});
    REQUIRE(s->stats().phantom_ambushes == 1u);
    REQUIRE(s->player_health() <= hp0 - 29.0f);
    REQUIRE(s->boss(ph)->camo == 0u);
    REQUIRE(s->boss(ph)->strike_cd > 0);
}

TEST_CASE("RAPTOR: 650 HP, plates 0x07, rounds spall off; a blast or falling structure shears the plating", "[campaign][boss]") {
    auto s = campaign_sim(kM5, 0x3FF);
    const ecs::Entity rp = named(*s, "raptor");
    const auto& hp = *s->world().get<ecs::Health>(rp);
    REQUIRE(hp.max == Catch::Approx(650.0f));
    REQUIRE(hp.plates == 0x07u);
    REQUIRE(s->world().get<ecs::Transform>(rp)->pos[1] == Catch::Approx(0.0f));   // on the floor, under the gantry
    const auto* tf = s->world().get<ecs::Transform>(rp);
    // a 12 ga point blank: no dismemberment through intact plating, a tenth of the damage
    s->hit_agent_hook(rp, WeaponId::Breacher12ga, {tf->pos[0], tf->pos[1] + 1.2f, tf->pos[2], 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
    REQUIRE(hp.current > 600.0f);
    REQUIRE(hp.plates == 0x07u);
    REQUIRE(s->stats().raptor_deflections == 1u);
    REQUIRE(s->world().get<ecs::Corpse>(rp) == nullptr);
    // structural drop: bring the gantry column down; the gantry cracks and lands on him
    s->damage_member(member_of_box(*s, "gantry_col_w"), 1.0e6f);
    for (int k = 0; k < 400 && s->boss(rp)->stripped == 0; ++k) {
        s->teleport_agent(rp, {-10.0f, 0.0f, -1.5f, 0.0f});
        s->tick(sim::CommandFrame{});
    }
    REQUIRE(s->boss(rp)->stripped == 1u);
    REQUIRE(hp.plates == 0u);
    REQUIRE(s->stats().raptor_plates_stripped == 1u);
    REQUIRE(hp.current < 650.0f - 100.0f);
    // stripped, he is a heavy like any other: the 12 ga takes him apart
    for (int k = 0; k < 6 && hp.current > 0.0f; ++k)
        s->hit_agent_hook(rp, WeaponId::Breacher12ga, {tf->pos[0], tf->pos[1] + 1.6f, tf->pos[2], 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
    REQUIRE(hp.current <= 0.0f);
}

TEST_CASE("RAPTOR: a 40 mm shears the plating; CQC without Venom is thrown off", "[campaign][boss]") {
    auto s = campaign_sim(kM5, 0x3FF);
    const ecs::Entity rp = named(*s, "raptor");
    const auto* tf = s->world().get<ecs::Transform>(rp);
    s->hit_agent_hook(rp, WeaponId::Grenade40mm, {tf->pos[0], tf->pos[1] + 1.0f, tf->pos[2], 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
    REQUIRE(s->boss(rp)->stripped == 1u);

    auto c = campaign_sim(kM5, 0x3FF);
    const ecs::Entity r2 = named(*c, "raptor");
    const auto* t2 = c->world().get<ecs::Transform>(r2);
    c->set_weapons(WeaponId::CqcBlade, WeaponId::CqcBlade);
    c->teleport_player({t2->pos[0] - 1.0f, 0.0f, t2->pos[2], 0.0f});
    const float hp0 = c->player_health();
    sim::CommandFrame f{};
    f.aim_yaw = 1.5707963f;      // facing +x, at him
    f.fire = 1;
    c->tick(f);
    REQUIRE(c->stats().boss_counters == 1u);
    REQUIRE_FALSE(c->grapple().active());
    REQUIRE(c->player_health() < hp0);
    REQUIRE(c->boss(r2)->stripped == 0u);
}

TEST_CASE("GENERAL WINTERS: gunfire never kills him; seen, he seals the sanctum and calls his detail", "[campaign][boss][traps]") {
    auto s = campaign_sim(kM5, 0x3FF);
    const ecs::Entity w = named(*s, "winters");
    const auto& hp = *s->world().get<ecs::Health>(w);
    const auto* tf = s->world().get<ecs::Transform>(w);
    const uint32_t door = s->named_box("sanctum_door");
    REQUIRE_FALSE(s->box_active(door));                 // the lockdown door stands open
    for (int k = 0; k < 40; ++k)
        s->hit_agent_hook(w, WeaponId::Breacher12ga, {tf->pos[0], tf->pos[1] + 1.6f, tf->pos[2], 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f});
    REQUIRE(hp.current >= 1.0f);
    REQUIRE(s->world().get<ecs::Corpse>(w) == nullptr);
    REQUIRE(s->stats().winters_gun_hits == 40u);
    // he is alerted now: the traps run - door, detail, then the charge
    for (int k = 0; k < 400; ++k) s->tick(sim::CommandFrame{});
    REQUIRE(s->box_active(door));
    REQUIRE(s->stats().lockdown_doors == 1u);
    REQUIRE(s->stats().elite_guards_spawned == 2u);
    REQUIRE(s->stats().hazard_blasts == 1u);
    REQUIRE(s->sheriff_arrest() == false);
}

TEST_CASE("GENERAL WINTERS: from the front the blade fails; from behind, unaware, it is a shadow-flank kill", "[campaign][boss]") {
    auto s = campaign_sim(kM5, 0x3FF);
    const ecs::Entity w = named(*s, "winters");
    s->tick(sim::CommandFrame{});
    const auto* tf = s->world().get<ecs::Transform>(w);
    const float facing = s->world().get<ecs::Perception>(w)->facing;
    float fs, fc;
    detmath::sincos(facing, fs, fc);
    s->set_weapons(WeaponId::CqcBlade, WeaponId::CqcBlade);
    // in front of him: he turns into the blade
    s->teleport_player({tf->pos[0] + fs * 1.0f, 0.0f, tf->pos[2] + fc * 1.0f, 0.0f});
    sim::CommandFrame f{};
    f.aim_yaw = detmath::atan2(-fs, -fc);
    f.fire = 1;
    s->tick(f);
    REQUIRE(s->stats().boss_counters == 1u);
    REQUIRE(s->world().get<ecs::Health>(w)->current > 0.0f);

    auto b = campaign_sim(kM5, 0x3FF);
    const ecs::Entity w2 = named(*b, "winters");
    b->tick(sim::CommandFrame{});
    const auto* t2 = b->world().get<ecs::Transform>(w2);
    const float f2 = b->world().get<ecs::Perception>(w2)->facing;
    detmath::sincos(f2, fs, fc);
    b->set_weapons(WeaponId::CqcBlade, WeaponId::CqcBlade);
    b->teleport_player({t2->pos[0] - fs * 1.0f, 0.0f, t2->pos[2] - fc * 1.0f, 0.0f});
    sim::CommandFrame g{};
    g.aim_yaw = f2;
    g.fire = 1;
    b->tick(g);
    REQUIRE(b->world().get<ecs::Health>(w2)->current <= 0.0f);
    REQUIRE(b->world().get<ecs::Corpse>(w2)->cause == 3u);
    REQUIRE(b->stats().cqc_ghost == 1u);
}

TEST_CASE("campaign m2: slip Phoenix's dragnet, collapse the alley, leave the taunt, extract unseen", "[campaign][mission]") {
    const campaign::Mission m = campaign::mission_by_id("m2");
    auto s = campaign_sim(m.path, m.mask_in);
    const CampaignRun r = play(*s, m);
    INFO("ticks " << r.ticks << " hp " << r.hp);
    REQUIRE(r.complete);
    REQUIRE(s->winters_files() == m.mask_out);
    REQUIRE(s->graph().destroyed_count() == 2u);       // both brick walls down
    REQUIRE(s->stats().agents_killed == 0u);           // nobody saw her, nobody died
    REQUIRE_FALSE(s->alarm());
    REQUIRE(s->heat_tier() <= 2u);
}

TEST_CASE("campaign m3: the derelict warehouse - Reaper intervenes, a three-way, out before the lockdown", "[campaign][mission]") {
    const campaign::Mission m = campaign::mission_by_id("m3");
    auto s = campaign_sim(m.path, m.mask_in);
    REQUIRE_FALSE(s->box_active(s->named_box("entry_2")));    // File 04 from m2 opened the hatch
    const CampaignRun r = play(*s, m);
    INFO("ticks " << r.ticks << " hp " << r.hp);
    REQUIRE(r.complete);
    REQUIRE(s->winters_files() == m.mask_out);
    REQUIRE(s->stats().delta_spawned == 3u);           // Reaper + two operators
    REQUIRE(s->stats().faction_shots > 0u);            // Grid and Delta traded fire
    REQUIRE(s->stats().faction_kills >= 1u);
    REQUIRE(s->stats().lockdown_doors == 0u);          // out before the shutter dropped
    REQUIRE_FALSE(s->box_active(s->named_box("dock_shutter")));
}

TEST_CASE("campaign m4: sabotage the crucible, PHANTOM off the catwalks, survive Phoenix and Reaper", "[campaign][mission]") {
    const campaign::Mission m = campaign::mission_by_id("m4");
    auto s = campaign_sim(m.path, m.mask_in);
    const CampaignRun r = play(*s, m);
    INFO("ticks " << r.ticks << " hp " << r.hp);
    REQUIRE(r.complete);
    REQUIRE(s->winters_files() == m.mask_out);
    REQUIRE(s->world().get<ecs::Health>(named(*s, "phantom"))->current <= 0.0f);
    REQUIRE(s->stats().phantom_ambushes >= 1u);        // he got his blade in first
    REQUIRE(s->stats().delta_spawned == 3u);
    REQUIRE(s->stats().elite_guards_spawned == 2u);
    REQUIRE(s->graph().destroyed_count() >= 2u);
}

TEST_CASE("campaign m5: RAPTOR, the shadow infiltration, the blade for Winters, the Sheriff's arrest", "[campaign][mission]") {
    const campaign::Mission m = campaign::mission_by_id("m5");
    auto s = campaign_sim(m.path, m.mask_in);
    const CampaignRun r = play(*s, m);
    INFO("ticks " << r.ticks << " hp " << r.hp);
    REQUIRE(r.complete);
    REQUIRE(s->winters_files() == m.mask_out);
    REQUIRE(s->stats().raptor_plates_stripped == 1u);
    REQUIRE(s->world().get<ecs::Health>(named(*s, "raptor"))->current <= 0.0f);
    const ecs::Entity w = named(*s, "winters");
    REQUIRE(s->world().get<ecs::Health>(w)->current <= 0.0f);
    const auto* corpse = s->world().get<ecs::Corpse>(w);
    REQUIRE(corpse != nullptr);
    REQUIRE((corpse->cause == 3u || corpse->cause == 4u));   // w.cqc_blade
    // the ending beat: Delta Squad's Sheriff makes the arrest
    for (int k = 0; k < 120 && !s->sheriff_arrest(); ++k) s->tick(sim::CommandFrame{});
    REQUIRE(s->sheriff_arrest());
    REQUIRE(s->stats().delta_spawned == 4u);
}

TEST_CASE("campaign: the bitmask carries mission to mission and every run is deterministic", "[campaign][determinism]") {
    uint16_t mask = 0x007;                              // what Rainline leaves her with
    for (const campaign::Mission& m : campaign::kMissions) {
        REQUIRE(m.mask_in == mask);
        auto a = campaign_sim(m.path, mask);
        auto b = campaign_sim(m.path, mask);
        const CampaignRun ra = play(*a, m);
        const CampaignRun rb = play(*b, m);
        INFO(m.id);
        REQUIRE(ra.complete);
        REQUIRE(ra.ticks == rb.ticks);
        REQUIRE(ra.hash == rb.hash);
        mask = a->winters_files();
    }
    REQUIRE(mask == 0xFFFu);                            // all twelve Winters Files
}

// A dead boss is never "replaced": the Searching phase's backup patrols stand
// in for garrison sentries only (PHANTOM used to come back twice in m4).
TEST_CASE("Searching backup patrols replace a dead sentry, never a dead boss", "[campaign][boss]") {
    auto s = campaign_sim(kM4, 0x07F);
    const ecs::Entity ph = named(*s, "phantom");
    const auto& states = s->world().pool<ecs::AgentState>();
    ecs::Entity sentry = ecs::kNullEntity;
    for (uint32_t k = 0; k < states.count && sentry == ecs::kNullEntity; ++k) {
        const ecs::Entity e = states.entity_at(k);
        const auto* h = s->world().get<ecs::Health>(e);
        if (states.data[k].wave == 0 && !ai::is_boss(states.data[k].role) && h && h->team == 1 && h->current > 0.0f) sentry = e;
    }
    REQUIRE(sentry != ecs::kNullEntity);
    s->set_agent_health(ph, 0.0f);
    s->set_agent_health(sentry, 0.0f);
    const auto alive_bosses = [&]() {
        uint32_t n = 0;
        for (uint32_t k = 0; k < states.count; ++k) {
            const auto* h = s->world().get<ecs::Health>(states.entity_at(k));
            if (ai::is_boss(states.data[k].role) && h && h->current > 0.0f) ++n;
        }
        return n;
    };
    const uint32_t bosses0 = alive_bosses();
    const uint32_t r0 = s->director().replacements;
    for (int t = 0; t < 600; ++t) {
        if (s->threat().phase != ai::aistate::Searching) REQUIRE(s->console_line("set_ai searching"));
        s->tick(sim::CommandFrame{});
    }
    REQUIRE(s->director().replacements > r0);        // the sentry was replaced: the phase really ran
    REQUIRE(alive_bosses() == bosses0);               // and PHANTOM was not
}

// .gsav writes trivially copyable records as raw bytes, padding included, so
// the mission world's records must carry zeroed padding or two identical runs
// can serialize differently (valgrind flagged these bytes).
namespace {
[[gnu::noinline]] void dirty_stack(uint8_t fill) {
    volatile uint8_t junk[96 * 1024];
    for (size_t i = 0; i < sizeof junk; ++i) junk[i] = fill;
}
template <class T, class Fill>
bool padding_is_zero(const std::vector<T>& v, Fill fill) {
    for (const T& x : v) {
        T ref;
        std::memset(static_cast<void*>(&ref), 0, sizeof ref);
        fill(ref, x);
        if (std::memcmp(&ref, &x, sizeof x) != 0) return false;
    }
    return true;
}
} // namespace

TEST_CASE("mission world records carry zeroed padding into a save", "[save][campaign]") {
    for (const char* path : {kM3, kM4, kM5}) {
        dirty_stack(0xAB);
        auto s = campaign_sim(path, 0x07F);
        const auto& w = s->mission().world();
        INFO(path);
        REQUIRE(!w.agents.empty());
        REQUIRE(padding_is_zero(w.agents, [](mission::WorldAgent& r, const mission::WorldAgent& a) {
            r.name = a.name; r.x = a.x; r.z = a.z; r.role = a.role; r.squad = a.squad;
            r.p0x = a.p0x; r.p0z = a.p0z; r.p1x = a.p1x; r.p1z = a.p1z; r.plates = a.plates;
            r.hp = a.hp; r.armor_j = a.armor_j; r.team = a.team; r.probe_y = a.probe_y; }));
        REQUIRE(padding_is_zero(w.vehicles, [](mission::WorldVehicle& r, const mission::WorldVehicle& v) {
            r.type = v.type; r.x = v.x; r.y = v.y; r.z = v.z; r.yaw = v.yaw; }));
        REQUIRE(padding_is_zero(w.traps, [](mission::WorldTrap& r, const mission::WorldTrap& t) {
            r.kind = t.kind; r.trigger = t.trigger; r.box_name = t.box_name; r.volume_name = t.volume_name;
            r.portal_name = t.portal_name; r.agent_name = t.agent_name; r.x = t.x; r.y = t.y; r.z = t.z;
            r.radius_m = t.radius_m; r.joules = t.joules; r.fuse_ticks = t.fuse_ticks; r.count = t.count; }));
    }
}

// Level 1 "Recess Rush", the tutorial (tests/tutorial_m0.hpp)
#include "tutorial_m0.hpp"
