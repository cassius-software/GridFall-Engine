// ===========================================================================
//  tests/test_m3_input.cpp - M3 acceptance tests for cross-platform controls
//
//    [devicedb]   profile loading, SDL-style resolution order, never-fail fallback
//    [coverage]   every profile binds every action the simulation consumes
//    [touch]      layout generation + validation on real device geometries
//    [stick]      deadzone hysteresis, radial normalisation, response curve
//    [look]       drag look, sensitivity, pitch clamp
//    [router]     per-scheme routing, edge latching, release-on-change
//    [autoconfig] the same intent from any device produces the same command
//    [transport]  report/event decoders, the loopback round trip, and (Linux)
//                 the evdev / hidraw backends driven through real fds
// ===========================================================================
#include <catch_amalgamated.hpp>

#include <cmath>
#include <cstring>

#include "input/devices.hpp"
#include "input/touch.hpp"
#include "input/input_router.hpp"
#include "input/transport.hpp"
#if defined(__linux__)
#include "input/transport_linux.hpp"
#include <sys/socket.h>
#include <unistd.h>
#endif

using namespace gridfall;
using namespace gridfall::input;

namespace {
const char* kDbPath = "content/data/input_profiles.cfg";

DeviceDescriptor desc(uint16_t vid, uint16_t pid, Bus bus, const char* name) {
    DeviceDescriptor d;
    d.vid = vid; d.pid = pid; d.bus = bus;
    std::snprintf(d.name, sizeof d.name, "%s", name);
    return d;
}

// The reference geometries the layout must satisfy. Values are logical points
// (CSS px), with the real safe-area insets of each device class.
struct DeviceGeometry {
    const char* name;
    float w, h;
    Insets insets;
};
const DeviceGeometry kGeometries[] = {
    {"iPhone SE (375x667)",   375.0f,  667.0f, {0.0f, 20.0f, 0.0f, 0.0f}},
    {"iPhone 15 (393x852)",   393.0f,  852.0f, {0.0f, 59.0f, 0.0f, 34.0f}},
    {"iPhone 15 landscape",   852.0f,  393.0f, {59.0f, 0.0f, 59.0f, 21.0f}},
    {"Pixel 8 (412x915)",     412.0f,  915.0f, {0.0f, 24.0f, 0.0f, 16.0f}},
    {"iPad Pro (1024x1366)", 1024.0f, 1366.0f, {0.0f, 24.0f, 0.0f, 20.0f}},
    {"small 320x480",         320.0f,  480.0f, {0.0f, 0.0f, 0.0f, 0.0f}},
};
} // namespace

// ---------------------------------------------------------------------------
//  [devicedb]
// ---------------------------------------------------------------------------
TEST_CASE("device database loads and every named family is present", "[devicedb]") {
    DeviceDatabase db;
    REQUIRE(db.load(kDbPath));
    CHECK(db.count() >= 15);

    const char* required[] = {
        "dualsense-edge-playstation-5", "dualsense-playstation-5", "dualshock-4",
        "xbox-series", "xbox-elite", "xbox-adaptive", "switch-pro", "steam-deck",
        "psvr2-sense", "generic-standard-gamepad", "keyboard-mouse", "touch-handset",
        "xr-hands-visionos",
    };
    for (const char* id : required) {
        INFO("missing profile " << id);
        CHECK(db.find_id(id) != nullptr);
    }
}

TEST_CASE("resolution follows the SDL order: exact, then name, then standard fallback", "[devicedb]") {
    DeviceDatabase db;
    REQUIRE(db.load(kDbPath));

    SECTION("exact VID/PID wins") {
        const DeviceProfile* p = db.resolve(desc(0x054c, 0x0df2, Bus::Usb, "DualSense Edge Wireless Controller"));
        REQUIRE(p != nullptr);
        CHECK(std::strcmp(p->id, "dualsense-edge-playstation-5") == 0);
    }
    SECTION("the same pad over Bluetooth resolves to the same profile") {
        const DeviceProfile* usb = db.resolve(desc(0x054c, 0x0df2, Bus::Usb, "DualSense Edge Wireless Controller"));
        const DeviceProfile* bt  = db.resolve(desc(0x054c, 0x0df2, Bus::Bluetooth, "Wireless Controller"));
        REQUIRE(usb != nullptr);
        REQUIRE(bt != nullptr);
        CHECK(std::strcmp(usb->id, bt->id) == 0);
    }
    SECTION("Xbox on Bluetooth") {
        const DeviceProfile* p = db.resolve(desc(0x045e, 0x0b12, Bus::Bluetooth, "Xbox Wireless Controller"));
        REQUIRE(p != nullptr);
        CHECK(std::strcmp(p->id, "xbox-series") == 0);
    }
    SECTION("an unknown pad still gets a working profile") {
        DeviceDescriptor d = desc(0x9999, 0x0001, Bus::Usb, "Mystery Pad");
        d.standard_mapping = true;
        const DeviceProfile* p = db.resolve(d);
        REQUIRE(p != nullptr);
        CHECK(std::strcmp(p->id, "generic-standard-gamepad") == 0);
        CHECK(profile_coverage(*p) == kAllActions);
    }
    SECTION("a touch pointer resolves to the touch scheme") {
        DeviceDescriptor d;
        d.hinted_kind = DeviceKind::Touch;
        const DeviceProfile* p = db.resolve(d);
        REQUIRE(p != nullptr);
        CHECK(p->scheme == Scheme::Touch);
    }
    SECTION("an xr-standard gamepad resolves to the XR scheme") {
        DeviceDescriptor d;
        d.xr_standard_mapping = true;
        const DeviceProfile* p = db.resolve(d);
        REQUIRE(p != nullptr);
        CHECK(p->scheme == Scheme::Xr);
    }
    SECTION("resolution is deterministic") {
        const DeviceDescriptor d = desc(0x054c, 0x0ce6, Bus::Usb, "DualSense Wireless Controller");
        const DeviceProfile* a = db.resolve(d);
        const DeviceProfile* b = db.resolve(d);
        REQUIRE(a != nullptr);
        CHECK(a == b);
    }
}

// ---------------------------------------------------------------------------
//  [coverage] - the mechanical form of "auto-configured perfectly"
// ---------------------------------------------------------------------------
TEST_CASE("every profile can produce every action the simulation consumes", "[coverage]") {
    DeviceDatabase db;
    REQUIRE(db.load(kDbPath));
    for (uint32_t i = 0; i < db.count(); ++i) {
        const DeviceProfile& p = db.at(i);
        INFO("profile " << p.id << " (" << scheme_name(p.scheme) << ")");
        CHECK(profile_coverage(p) == kAllActions);
    }
}

TEST_CASE("a gamepad profile missing a trigger is reported incomplete", "[coverage]") {
    DeviceProfile p{};
    std::snprintf(p.id, sizeof p.id, "broken");
    p.scheme = Scheme::Gamepad;
    // no bindings at all -> only move/look
    CHECK(profile_coverage(p) == (ActMove | ActLook));
    // adding the two triggers makes fire/fire_left reachable
    p.buttons[sem::R2].src = Src::AxisPlus; p.buttons[sem::R2].index = 5;
    p.buttons[sem::L2].src = Src::AxisPlus; p.buttons[sem::L2].index = 4;
    CHECK((profile_coverage(p) & (ActFire | ActFireLeft)) == (ActFire | ActFireLeft));
}

// ---------------------------------------------------------------------------
//  [touch] layout
// ---------------------------------------------------------------------------
TEST_CASE("touch layout is valid on every reference geometry, both hands", "[touch][layout]") {
    for (const DeviceGeometry& g : kGeometries) {
        for (int lh = 0; lh < 2; ++lh) {
            TouchLayout L = make_touch_layout(g.w, g.h, g.insets, lh != 0);
            const char* why = "";
            INFO(g.name << " left_handed=" << lh);
            CHECK(layout_valid(L, why));
            CHECK(std::strcmp(why, "ok") == 0);
            // HIG minimum for every target
            for (uint32_t b = 0; b < static_cast<uint32_t>(TouchButton::Count); ++b) {
                CHECK(L.button[b].w >= 44.0f);
                CHECK(L.button[b].h >= 44.0f);
            }
        }
    }
}

TEST_CASE("handedness mirrors the layout without moving it off the screen", "[touch][layout]") {
    Insets in{0.0f, 59.0f, 0.0f, 34.0f};
    TouchLayout right = make_touch_layout(393.0f, 852.0f, in, false);
    TouchLayout left  = make_touch_layout(393.0f, 852.0f, in, true);
    CHECK(right.stick_zone.x < 393.0f * 0.5f);
    CHECK(left.stick_zone.x > 393.0f * 0.5f);
    CHECK(right.button[static_cast<uint32_t>(TouchButton::Fire)].x >
          left.button[static_cast<uint32_t>(TouchButton::Fire)].x);
    const char* why = "";
    CHECK(layout_valid(left, why));
    CHECK(layout_valid(right, why));
}

TEST_CASE("layout shrinks the primary button before it violates the minimum", "[touch][layout]") {
    Insets none{};
    TouchLayout big = make_touch_layout(1024.0f, 1366.0f, none, false);
    TouchLayout small = make_touch_layout(320.0f, 480.0f, none, false);
    CHECK(big.button[static_cast<uint32_t>(TouchButton::Fire)].w >
          small.button[static_cast<uint32_t>(TouchButton::Fire)].w);
    CHECK(small.button[static_cast<uint32_t>(TouchButton::Fire)].w >= 44.0f);
    const char* why = "";
    CHECK(layout_valid(small, why));
}

TEST_CASE("no control lands in the system gesture margin", "[touch][layout]") {
    Insets in{0.0f, 59.0f, 0.0f, 34.0f};
    TouchLayout L = make_touch_layout(393.0f, 852.0f, in, false);
    for (const Rect& b : L.button) {
        CHECK(b.x >= in.left + 24.0f - 0.01f);
        CHECK(b.y >= in.top + 24.0f - 0.01f);
        CHECK(b.x + b.w <= 393.0f - in.right - 24.0f + 0.01f);
        CHECK(b.y + b.h <= 852.0f - in.bottom - 24.0f + 0.01f);
    }
}

// ---------------------------------------------------------------------------
//  [stick]
// ---------------------------------------------------------------------------
TEST_CASE("floating stick engages past the dead zone and releases with hysteresis", "[stick]") {
    StickConfig c;
    c.radius_px = 100.0f;
    c.dead_in = 0.20f;
    c.dead_out = 0.12f;
    c.curve = 1.0f;

    StickState s{};
    stick_begin(s, c, 500.0f, 700.0f, 7);
    REQUIRE(s.active == 1);

    // inside the dead zone: no output
    CHECK(stick_move(s, c, 505.0f, 700.0f, 7));
    CHECK(s.x == 0.0f);
    CHECK(s.y == 0.0f);
    CHECK(s.engaged == 0);

    // past the entry threshold: engaged
    CHECK(stick_move(s, c, 530.0f, 700.0f, 7));
    CHECK(s.engaged == 1);
    CHECK(s.x > 0.0f);

    // back below the entry threshold but above exit: stays engaged (hysteresis)
    CHECK(stick_move(s, c, 515.0f, 700.0f, 7));
    CHECK(s.engaged == 1);
    CHECK(s.x > 0.0f);

    // below the exit threshold: released
    CHECK(stick_move(s, c, 505.0f, 700.0f, 7));
    CHECK(s.engaged == 0);
    CHECK(s.x == 0.0f);

    // a foreign pointer never drives this stick
    CHECK_FALSE(stick_move(s, c, 900.0f, 100.0f, 99));
}

TEST_CASE("stick output is radially normalised, so diagonals are not faster", "[stick]") {
    StickConfig c;
    c.radius_px = 100.0f;
    c.dead_in = 0.1f;
    c.dead_out = 0.05f;
    c.curve = 2.0f;

    StickState s{};
    stick_begin(s, c, 0.0f, 0.0f, 1);
    // a hard diagonal push cannot exceed unit magnitude
    CHECK(stick_move(s, c, 200.0f, 200.0f, 1));
    const float mag = std::sqrt(s.x * s.x + s.y * s.y);
    CHECK(mag <= 1.0001f);
    CHECK(mag > 0.9f);

    // half push stays under a full push on both a cardinal and a diagonal
    StickState h{};
    stick_begin(h, c, 0.0f, 0.0f, 2);
    CHECK(stick_move(h, c, 50.0f, 0.0f, 2));
    const float half = std::sqrt(h.x * h.x + h.y * h.y);
    CHECK(half > 0.0f);
    CHECK(half < mag);

    // direction survives: pushing right gives +x only
    CHECK(h.x > 0.0f);
    CHECK(std::fabs(h.y) < 1e-6f);
}

TEST_CASE("touch stick uses the same maths as the engine stick", "[stick][touch]") {
    TouchLayout L = make_touch_layout(393.0f, 852.0f, Insets{0.0f, 59.0f, 0.0f, 34.0f}, false);
    StickConfig c;
    c.radius_px = L.stick_radius_px;
    c.dead_in = 0.14f;
    c.dead_out = 0.10f;
    StickState s{};
    // thumb lands anywhere in the zone: the origin follows the thumb (floating)
    const float tx = L.stick_zone.x + L.stick_zone.w * 0.5f;
    const float ty = L.stick_zone.y + L.stick_zone.h * 0.8f;
    stick_begin(s, c, tx, ty, 3);
    CHECK(stick_move(s, c, tx, ty - L.stick_radius_px, 3));   // push up
    CHECK(s.y < -0.9f);                                       // screen-up = negative y
    CHECK(std::fabs(s.x) < 1e-6f);
}

// ---------------------------------------------------------------------------
//  [look]
// ---------------------------------------------------------------------------
TEST_CASE("drag look accumulates yaw right and pitch up", "[look]") {
    LookState s{};
    LookConfig c;
    c.sensitivity = 0.003f;
    look_begin(s, 300.0f, 400.0f, 5);
    CHECK(look_move(s, 320.0f, 380.0f, 5));
    float yaw_delta = 0.0f, pitch_delta = 0.0f;
    look_take(s, c, yaw_delta, pitch_delta);
    CHECK(yaw_delta > 0.0f);     // dragging right turns right
    CHECK(pitch_delta > 0.0f);   // dragging up looks up
    // the accumulator is consumed exactly once
    look_take(s, c, yaw_delta, pitch_delta);
    CHECK(yaw_delta == 0.0f);
    CHECK(pitch_delta == 0.0f);
    // ending the drag stops delivery
    look_end(s);
    CHECK_FALSE(look_move(s, 400.0f, 400.0f, 5));
}

// ---------------------------------------------------------------------------
//  [router]
// ---------------------------------------------------------------------------
namespace {
// One router bound to a named profile, ready to poll.
struct Fixture {
    DeviceDatabase db;
    InputRouter router;
    const DeviceProfile* prof = nullptr;

    explicit Fixture(const char* id, float screen_w = 0.0f, float screen_h = 0.0f,
                     Insets insets = Insets{}, bool left_handed = false) {
        REQUIRE(db.load(kDbPath));
        prof = db.find_id(id);
        REQUIRE(prof != nullptr);
        router.configure(*prof);
        if (screen_w > 0.0f)
            router.set_layout(make_touch_layout(screen_w, screen_h, insets, left_handed));
    }
};
} // namespace

TEST_CASE("gamepad: triggers fire with hysteresis, face buttons latch edges", "[router][gamepad]") {
    Fixture fx("dualsense-edge-playstation-5");
    RawInput in;
    in.kind = DeviceKind::DualSense;

    // below the press threshold: nothing
    in.axes[5] = 0.20f;
    sim::CommandFrame f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.fire == 0);

    // above: fires
    in.axes[5] = 0.60f;
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.fire == 1);

    // between release and press while already firing: stays firing
    in.axes[5] = 0.30f;
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.fire == 1);

    // below release: stops
    in.axes[5] = 0.10f;
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.fire == 0);

    // North is swap: one frame only, even if the button stays down
    in.axes[5] = 0.0f;
    in.buttons = 1u << 3;
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.swap == 1);
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.swap == 0);
}

TEST_CASE("gamepad: stick deadzone and look rate follow the profile", "[router][gamepad]") {
    Fixture fx("xbox-series");
    RawInput in;
    in.kind = DeviceKind::Xbox;

    in.axes[0] = 0.10f;                      // inside the 0.18 dead zone
    sim::CommandFrame f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.move_x == 0.0f);

    in.axes[0] = 1.0f;                       // full deflection
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.move_x > 0.9f);

    in.axes[0] = 0.0f;
    in.axes[2] = 1.0f;                       // right stick full right
    f = fx.router.poll(in, 1.0f / 60.0f);
    // aim_yaw is right-handed about +Y (facing = (sin, 0, cos)): looking right LOWERS it
    CHECK(f.aim_yaw < 0.0f);
    CHECK(f.aim_yaw > -0.2f);                // one frame, not a teleport
}

TEST_CASE("gamepad: gyro turns and tilts the view the way the pad moves", "[router][gamepad]") {
    // Pad frame: X right, Y up, Z toward the player, right-handed rates.
    Fixture fx("dualsense-edge-playstation-5");
    RawInput in;
    in.kind = DeviceKind::DualSense;
    in.gyro[1] = 1.0f;                       // pad turned LEFT at 1 rad/s
    sim::CommandFrame f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.aim_yaw > 0.0f);                 // view turns left: a larger world yaw
    const float yaw_after_left = f.aim_yaw;
    in.gyro[1] = 0.0f;
    in.gyro[0] = 1.0f;                       // nose tipped UP at 1 rad/s
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.aim_yaw == Catch::Approx(yaw_after_left));
    CHECK(f.aim_pitch > 0.0f);               // view looks up, like the stick pushed up
}

TEST_CASE("keyboard: WASD is normalised and mouse look is symmetric", "[router][keys]") {
    Fixture fx("keyboard-mouse");
    RawInput in;
    in.kind = DeviceKind::KeyboardMouse;

    in.keys = static_cast<uint16_t>(key::W | key::D);
    sim::CommandFrame f = fx.router.poll(in, 1.0f / 60.0f);
    const float mag = std::sqrt(f.move_x * f.move_x + f.move_z * f.move_z);
    CHECK(mag <= 1.0001f);
    CHECK(f.move_x > 0.5f);
    CHECK(f.move_z > 0.5f);

    in.keys = 0;
    in.mouse_dx = 100.0f;
    f = fx.router.poll(in, 1.0f / 60.0f);
    const float yaw_right = f.aim_yaw;
    in.mouse_dx = -100.0f;
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(std::fabs(f.aim_yaw) < 1e-4f);     // symmetric back to centre
    CHECK(yaw_right < 0.0f);                 // mouse right turns right: yaw goes down
}

TEST_CASE("touch: multi-touch moves and fires at the same time", "[router][touch]") {
    Insets in{0.0f, 59.0f, 0.0f, 34.0f};
    Fixture fx("touch-handset", 393.0f, 852.0f, in, false);
    const TouchLayout& L = fx.router.layout();
    REQUIRE(L.screen_w == 393.0f);

    const float sx = L.stick_zone.x + L.stick_zone.w * 0.5f;
    const float sy = L.stick_zone.y + L.stick_zone.h * 0.7f;
    const Rect fire = L.button[static_cast<uint32_t>(TouchButton::Fire)];
    const float fx_x = fire.x + fire.w * 0.5f;
    const float fx_y = fire.y + fire.h * 0.5f;

    RawInput raw;
    raw.kind = DeviceKind::Touch;
    raw.screen_w = 393.0f;
    raw.screen_h = 852.0f;

    raw.pointer_count = 2;
    raw.pointer[0] = TouchPointIn{11, sx, sy, 0};
    sim::CommandFrame f = fx.router.poll(raw, 1.0f / 60.0f);
    CHECK(f.move_x == 0.0f);            // just landed: origin, no deflection yet

    raw.pointer[0] = TouchPointIn{11, sx, sy - L.stick_radius_px * 1.4f, 1};
    raw.pointer[1] = TouchPointIn{12, fx_x, fx_y, 0};
    f = fx.router.poll(raw, 1.0f / 60.0f);
    CHECK(f.move_z > 0.9f);             // pushing up moves forward
    CHECK(f.fire == 1);                 // and the same frame is firing

    // lifting the stick finger stops movement but not fire
    raw.pointer[0] = TouchPointIn{11, sx, sy, 2};
    raw.pointer[1] = TouchPointIn{12, fx_x, fx_y, 1};
    f = fx.router.poll(raw, 1.0f / 60.0f);
    CHECK(f.move_x == 0.0f);
    CHECK(f.move_z == 0.0f);
    CHECK(f.fire == 1);

    // lifting everything releases fire
    raw.pointer[1] = TouchPointIn{12, fx_x, fx_y, 2};
    f = fx.router.poll(raw, 1.0f / 60.0f);
    CHECK(f.fire == 0);
}

TEST_CASE("touch: a cancelled pointer never leaves a stuck control", "[router][touch]") {
    Insets in{0.0f, 59.0f, 0.0f, 34.0f};
    Fixture fx("touch-handset", 393.0f, 852.0f, in, false);
    const TouchLayout& L = fx.router.layout();
    const Rect fire = L.button[static_cast<uint32_t>(TouchButton::Fire)];

    RawInput raw;
    raw.kind = DeviceKind::Touch;
    raw.screen_w = 393.0f; raw.screen_h = 852.0f;
    raw.pointer_count = 1;
    raw.pointer[0] = TouchPointIn{3, fire.x + 4.0f, fire.y + 4.0f, 0};
    CHECK(fx.router.poll(raw, 1.0f / 60.0f).fire == 1);
    raw.pointer[0] = TouchPointIn{3, fire.x + 4.0f, fire.y + 4.0f, 2};   // cancel
    CHECK(fx.router.poll(raw, 1.0f / 60.0f).fire == 0);
}

TEST_CASE("touch: rotating the device regenerates the layout", "[router][touch]") {
    Insets in{59.0f, 0.0f, 59.0f, 21.0f};
    Fixture fx("touch-handset", 852.0f, 393.0f, in, false);
    CHECK(fx.router.layout().screen_w == 852.0f);
    RawInput raw;
    raw.kind = DeviceKind::Touch;
    raw.screen_w = 393.0f;   // rotated to portrait mid-session
    raw.screen_h = 852.0f;
    raw.pointer_count = 0;
    fx.router.poll(raw, 1.0f / 60.0f);
    CHECK(fx.router.layout().screen_w == 393.0f);
    CHECK(fx.router.layout().screen_h == 852.0f);
}

TEST_CASE("xr: gaze aims, right pinch fires, left pinch fires the left hand", "[router][xr]") {
    Fixture fx("xr-hands-visionos");
    RawInput in;
    in.kind = DeviceKind::XrHand;
    in.gaze_yaw = 0.40f;
    in.gaze_pitch = -0.15f;

    sim::CommandFrame f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.aim_yaw == Catch::Approx(0.40f));
    CHECK(f.aim_pitch == Catch::Approx(-0.15f));
    CHECK(f.fire == 0);

    in.pinch = 1;
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.fire == 1);
    CHECK(f.fire_left == 0);

    in.pinch = 0;
    in.pinch_left = 1;
    f = fx.router.poll(in, 1.0f / 60.0f);
    CHECK(f.fire_left == 1);
    CHECK(f.fire == 0);
}

TEST_CASE("xr: the gesture set covers swap, crouch, sprint, mount and venom", "[router][xr]") {
    Fixture fx("xr-hands-visionos");
    RawInput in;
    in.kind = DeviceKind::XrHand;

    SECTION("double pinch swaps hands") {
        in.pinch_count = 2;
        CHECK(fx.router.poll(in, 1.0f / 60.0f).swap == 1);
    }
    SECTION("lowered hand crouches") {
        in.hand_y = -0.30f;
        CHECK(fx.router.poll(in, 1.0f / 60.0f).crouch == 1);
    }
    SECTION("hand pushed forward sprints") {
        in.hand_z = 0.40f;
        const sim::CommandFrame f = fx.router.poll(in, 1.0f / 60.0f);
        CHECK(f.sprint == 1);
        CHECK(f.crouch == 0);
    }
    SECTION("reach out and pinch mounts") {
        in.hand_z = 0.40f;
        in.hand_y = 0.20f;
        in.pinch = 1;
        CHECK(fx.router.poll(in, 1.0f / 60.0f).mount == 1);
    }
    SECTION("holding a pinch for 0.6 s pops Venom") {
        in.hand_y = 0.0f;
        in.hand_z = 0.0f;
        in.pinch = 1;
        sim::CommandFrame f{};
        for (int i = 0; i < 40; ++i) f = fx.router.poll(in, 1.0f / 60.0f);
        CHECK(f.venom == 1);
        in.pinch = 0;
        f = fx.router.poll(in, 1.0f / 60.0f);
        CHECK(f.venom == 0);
    }
}

TEST_CASE("switching devices never leaves a held input stuck", "[router][autoconfig]") {
    Fixture fx("dualsense-edge-playstation-5");
    RawInput in;
    in.kind = DeviceKind::DualSense;
    in.axes[5] = 1.0f;                      // holding the trigger
    in.axes[0] = 1.0f;                      // and pushing the stick
    CHECK(fx.router.poll(in, 1.0f / 60.0f).fire == 1);

    // the pad is unplugged and a touchscreen takes over
    const DeviceProfile* touch = fx.db.find_id("touch-handset");
    REQUIRE(touch != nullptr);
    fx.router.configure(*touch);
    RawInput empty;
    empty.kind = DeviceKind::Touch;
    empty.screen_w = 393.0f; empty.screen_h = 852.0f;
    empty.pointer_count = 0;
    const sim::CommandFrame f = fx.router.poll(empty, 1.0f / 60.0f);
    CHECK(f.fire == 0);
    CHECK(f.fire_left == 0);
    CHECK(f.move_x == 0.0f);
    CHECK(f.move_z == 0.0f);
    CHECK(f.crouch == 0);
    CHECK(f.sprint == 0);
}

TEST_CASE("routing is deterministic: same stream, same frames", "[router][autoconfig]") {
    DeviceDatabase db;
    REQUIRE(db.load(kDbPath));
    const DeviceProfile* p = db.find_id("xbox-elite");
    REQUIRE(p != nullptr);

    RawInput stream[16];
    for (uint32_t i = 0; i < 16; ++i) {
        stream[i].kind = DeviceKind::Xbox;
        stream[i].axes[0] = (i % 5) * 0.2f - 0.4f;
        stream[i].axes[1] = (i % 3) * 0.3f - 0.3f;
        stream[i].axes[4] = (i % 4 == 0) ? 0.9f : 0.0f;
        stream[i].axes[5] = (i % 4 == 1) ? 0.8f : 0.0f;
        stream[i].buttons = (i % 7 == 0) ? (1u << 3) : 0u;
        stream[i].gyro[1] = (i % 2) ? 0.2f : -0.2f;
    }
    InputRouter a, b;
    a.configure(*p);
    b.configure(*p);
    for (uint32_t i = 0; i < 16; ++i) {
        const sim::CommandFrame fa = a.poll(stream[i], 1.0f / 60.0f);
        const sim::CommandFrame fb = b.poll(stream[i], 1.0f / 60.0f);
        INFO("step " << i);
        CHECK(fa == fb);
    }
}

// ---------------------------------------------------------------------------
//  [autoconfig] - the same intent, four different devices, one command
// ---------------------------------------------------------------------------
TEST_CASE("the same intent produces the same command on every device", "[autoconfig]") {
    DeviceDatabase db;
    REQUIRE(db.load(kDbPath));

    // ---- forward + fire ------------------------------------------------
    RawInput pad{};
    pad.kind = DeviceKind::DualSense;
    pad.axes[1] = -1.0f;      // left stick up
    pad.axes[5] = 1.0f;       // R2 fully down

    RawInput keys{};
    keys.kind = DeviceKind::KeyboardMouse;
    keys.keys = static_cast<uint16_t>(key::W | key::Space);

    Insets ins{0.0f, 59.0f, 0.0f, 34.0f};
    TouchLayout L = make_touch_layout(393.0f, 852.0f, ins, false);
    RawInput touch{};
    touch.kind = DeviceKind::Touch;
    touch.screen_w = 393.0f; touch.screen_h = 852.0f;
    touch.pointer_count = 2;
    const float sx = L.stick_zone.x + L.stick_zone.w * 0.5f;
    const float sy = L.stick_zone.y + L.stick_zone.h * 0.6f;
    touch.pointer[0] = TouchPointIn{1, sx, sy, 0};
    touch.pointer[1] = TouchPointIn{2, L.button[static_cast<uint32_t>(TouchButton::Fire)].x + 4.0f,
                                    L.button[static_cast<uint32_t>(TouchButton::Fire)].y + 4.0f, 0};

    InputRouter r_pad, r_keys, r_touch;
    r_pad.configure(*db.find_id("dualsense-edge-playstation-5"));
    r_keys.configure(*db.find_id("keyboard-mouse"));
    r_touch.configure(*db.find_id("touch-handset"));
    r_touch.set_layout(L);

    // touch needs two polls: the first plants the stick, the second deflects it
    r_touch.poll(touch, 1.0f / 60.0f);
    touch.pointer[0] = TouchPointIn{1, sx, sy - L.stick_radius_px * 1.6f, 1};

    const sim::CommandFrame f_pad = r_pad.poll(pad, 1.0f / 60.0f);
    const sim::CommandFrame f_keys = r_keys.poll(keys, 1.0f / 60.0f);
    const sim::CommandFrame f_touch = r_touch.poll(touch, 1.0f / 60.0f);

    for (const sim::CommandFrame* f : {&f_pad, &f_keys, &f_touch}) {
        CHECK(f->move_z > 0.9f);
        CHECK(std::fabs(f->move_x) < 0.05f);
        CHECK(f->fire == 1);
        CHECK(f->fire_left == 0);
    }
}

// ===========================================================================
//  [transport]
// ===========================================================================
namespace {
using namespace gridfall::input::transport;

constexpr uint32_t bit(uint8_t w) { return 1u << w; }

PadSnapshot forward_and_fire() {
    PadSnapshot p;
    p.ly = 0;            // left stick fully up
    p.r2 = 255;          // R2 fully down
    return p;
}
} // namespace

TEST_CASE("DualSense USB input report decodes to the standard layout", "[transport][dualsense]") {
    PadSnapshot p;
    p.lx = 255; p.ly = 0; p.rx = 0; p.ry = 128; p.l2 = 51; p.r2 = 255;
    p.buttons = bit(w3c::South) | bit(w3c::North) | bit(w3c::L1) | bit(w3c::Start) |
                bit(w3c::DUp) | bit(w3c::DRight) | bit(w3c::Guide) | bit(w3c::Mute) | bit(w3c::R3);
    p.gyro[1] = 16;        // 1 deg/s yaw (raw: 16 counts per deg/s)
    p.accel[1] = 8192;     // 1 g up
    uint8_t rep[kDsInputBtSize];
    REQUIRE(encode_dualsense_input(rep, p, Bus::Usb) == 64u);
    REQUIRE(rep[0] == 0x01);
    REQUIRE((rep[8] & 0x0F) == 1);                  // hat NE
    REQUIRE((rep[8] & 0xA0) == 0xA0);               // cross + triangle

    RawInput in{};
    REQUIRE(decode_dualsense(rep, 64, false, in) == Decode::Ok);
    CHECK(in.kind == DeviceKind::DualSense);
    CHECK(in.axes[axis::LX] == 1.0f);
    CHECK(in.axes[axis::LY] == -1.0f);              // up is -1, as on the web
    CHECK(in.axes[axis::RX] == -1.0f);
    CHECK(in.axes[axis::RY] == 0.0f);
    CHECK(in.axes[axis::L2] == Catch::Approx(0.2f));
    CHECK(in.axes[axis::R2] == 1.0f);
    const uint32_t want = p.buttons | bit(w3c::L2) | bit(w3c::R2);   // analog > 0 sets the digital bit
    CHECK(in.buttons == want);
    CHECK(in.gyro[1] == Catch::Approx(0.0174533f).epsilon(1e-4));
    CHECK(in.accel[1] == Catch::Approx(9.80665f).epsilon(1e-5));
}

TEST_CASE("Bluetooth 0x31 input is CRC-checked; corrupt packets never reach the router", "[transport][dualsense][bluetooth]") {
    PadSnapshot p = forward_and_fire();
    p.buttons = bit(w3c::West);
    uint8_t rep[kDsInputBtSize];
    REQUIRE(encode_dualsense_input(rep, p, Bus::Bluetooth, 5) == 78u);
    REQUIRE(rep[0] == 0x31);
    REQUIRE(rep[1] == 0x50);

    RawInput in{};
    REQUIRE(decode_dualsense(rep, 78, false, in) == Decode::Ok);
    CHECK(in.axes[axis::LY] == -1.0f);
    CHECK(in.buttons == (bit(w3c::West) | bit(w3c::R2)));

    // a single flipped bit anywhere in the body must be rejected and must not
    // touch the last good state
    RawInput keep = in;
    for (int i : {1, 2, 9, 40, 73}) {
        uint8_t bad[kDsInputBtSize];
        std::memcpy(bad, rep, sizeof bad);
        bad[i] ^= 0x04;
        REQUIRE(decode_dualsense(bad, 78, false, in) == Decode::BadCrc);
        REQUIRE(std::memcmp(&in, &keep, sizeof in) == 0);
    }
    REQUIRE(decode_dualsense(rep, 77, false, in) == Decode::Short);
    const uint8_t junk[4] = {0x7F, 0, 0, 0};
    REQUIRE(decode_dualsense(junk, 4, false, in) == Decode::UnknownReport);
}

TEST_CASE("Bluetooth simple report (before enhanced mode) still plays", "[transport][dualsense][bluetooth]") {
    // 0x01, 10 bytes: LX LY RX RY, faces+hat, shoulders, PS/pad+counter, L2, R2
    const uint8_t r[10] = {0x01, 128, 0, 128, 128, 0x24 /*cross + hat S*/, 0x01 /*L1*/, 0xF1 /*PS+counter*/, 0, 200};
    RawInput in{};
    REQUIRE(decode_dualsense(r, 10, false, in) == Decode::Ok);
    CHECK(in.axes[axis::LY] == -1.0f);
    CHECK(in.axes[axis::R2] == Catch::Approx(200.0f / 255.0f));
    CHECK(in.buttons == (bit(w3c::South) | bit(w3c::DDown) | bit(w3c::L1) | bit(w3c::Guide)));
    DualSenseSession s;
    REQUIRE(s.feed(r, 10) == Decode::Ok);
    CHECK(s.bus == Bus::Bluetooth);                 // learned from the report shape
}

TEST_CASE("Edge back paddles and Fn buttons decode only on the Edge", "[transport][dualsense]") {
    PadSnapshot p;
    p.buttons = bit(w3c::Paddle1) | bit(w3c::Paddle2) | bit(w3c::Paddle3) | bit(w3c::Paddle4);
    uint8_t rep[kDsInputBtSize];
    encode_dualsense_input(rep, p, Bus::Usb);
    REQUIRE(rep[10] == 0xF0);
    RawInput edge{}, plain{};
    REQUIRE(decode_dualsense(rep, 64, true, edge) == Decode::Ok);
    REQUIRE(decode_dualsense(rep, 64, false, plain) == Decode::Ok);
    CHECK(edge.buttons == p.buttons);
    CHECK(plain.buttons == 0u);
}

TEST_CASE("XInput state maps to the standard layout with +y down", "[transport][xinput]") {
    XInputGamepad g;
    g.buttons = xi::A | xi::Y | xi::LB | xi::Back | xi::DLeft | xi::Guide;
    g.left_trigger = 255; g.right_trigger = 20;     // RT below the 30 threshold: analog only
    g.thumb_lx = -32768; g.thumb_ly = 32767; g.thumb_rx = 32767; g.thumb_ry = -32768;
    RawInput in{};
    decode_xinput(g, in);
    CHECK(in.kind == DeviceKind::Xbox);
    CHECK(in.axes[axis::LX] == -1.0f);
    CHECK(in.axes[axis::LY] == -1.0f);              // stick pushed up -> -1
    CHECK(in.axes[axis::RX] == 1.0f);
    CHECK(in.axes[axis::RY] == 1.0f);
    CHECK(in.axes[axis::L2] == 1.0f);
    CHECK(in.axes[axis::R2] == Catch::Approx(20.0f / 255.0f));
    CHECK(in.buttons == (bit(w3c::South) | bit(w3c::North) | bit(w3c::L1) | bit(w3c::Back) |
                         bit(w3c::DLeft) | bit(w3c::Guide) | bit(w3c::L2)));
    const XInputVibrationRaw v = xinput_vibration({255, 128});
    CHECK(v.left == 65535);
    CHECK(v.right == 128 * 257);
}

TEST_CASE("evdev: ranges, face labels, hat, and SYN_DROPPED recovery", "[transport][evdev]") {
    // hid-playstation: sticks 0..255, triggers 0..255, positional faces, hat axes
    EvdevDecoder d;
    d.configure(EvdevRole::Gamepad, FaceLabels::Positional);
    for (uint16_t c : {ev::AbsX, ev::AbsY, ev::AbsRX, ev::AbsRY, ev::AbsZ, ev::AbsRZ}) d.set_abs(c, 0, 255);
    d.set_abs(ev::AbsHat0X, -1, 1);
    d.set_abs(ev::AbsHat0Y, -1, 1);
    const EvdevEvent stream[] = {
        {ev::Abs, ev::AbsX, 128}, {ev::Abs, ev::AbsY, 0}, {ev::Abs, ev::AbsRZ, 255},
        {ev::Key, evk::BtnNorth, 1}, {ev::Abs, ev::AbsHat0X, 1}, {ev::Syn, ev::SynReport, 0},
    };
    int frames = 0;
    for (const EvdevEvent& e : stream) frames += d.feed(e) ? 1 : 0;
    REQUIRE(frames == 1);
    RawInput in{};
    d.take(in);
    CHECK(in.axes[axis::LY] == -1.0f);
    CHECK(std::fabs(in.axes[axis::LX]) < 0.01f);
    CHECK(in.axes[axis::R2] == 1.0f);
    CHECK(in.buttons == (bit(w3c::North) | bit(w3c::DRight) | bit(w3c::R2)));   // R2 bit from the analog axis

    // xpad keeps the letter aliases: 0x133 (BTN_X) is the LEFT face button
    EvdevDecoder x;
    x.configure(EvdevRole::Gamepad, FaceLabels::XboxLetters);
    x.feed({ev::Key, evk::BtnNorth, 1});
    x.feed({ev::Syn, ev::SynReport, 0});
    x.take(in);
    CHECK(in.buttons == bit(w3c::West));

    // SYN_DROPPED: everything up to and including the next SYN_REPORT is
    // discarded; the backend must re-read state before the next frame
    d.feed({ev::Syn, ev::SynDropped, 0});
    CHECK_FALSE(d.feed({ev::Key, evk::BtnSouth, 1}));
    CHECK_FALSE(d.feed({ev::Syn, ev::SynReport, 0}));
    CHECK(d.needs_resync);
    d.take(in);
    CHECK((in.buttons & bit(w3c::South)) == 0u);    // the dropped press never landed
    int32_t vals[ev::kAbsCount] = {};
    vals[ev::AbsX] = 128; vals[ev::AbsY] = 128; vals[ev::AbsRX] = 128; vals[ev::AbsRY] = 128;
    d.resync(bit(w3c::South), vals, ev::kAbsCount);
    d.take(in);
    CHECK(in.buttons == bit(w3c::South));
    CHECK(std::fabs(in.axes[axis::LY]) < 0.01f);
    CHECK_FALSE(d.needs_resync);
}

TEST_CASE("evdev keyboard + mouse and WM_INPUT records reach the router", "[transport][evdev][rawinput]") {
    DeviceDatabase db;
    REQUIRE(db.load(kDbPath));
    const DeviceProfile* km = db.find_id("keyboard-mouse");
    REQUIRE(km);

    EvdevDecoder d;
    d.configure(EvdevRole::KeyboardMouse, FaceLabels::Positional);
    for (const EvdevEvent& e : {EvdevEvent{ev::Key, evk::W, 1}, EvdevEvent{ev::Key, evk::LeftShift, 1},
                                EvdevEvent{ev::Rel, ev::RelX, 12}, EvdevEvent{ev::Rel, ev::RelX, 8},
                                EvdevEvent{ev::Key, evk::BtnLeft, 1}, EvdevEvent{ev::Syn, ev::SynReport, 0}})
        d.feed(e);
    RawInput a{};
    d.take(a);
    CHECK(a.keys == (key::W | key::Shift));
    CHECK(a.mouse_dx == 20.0f);
    CHECK(a.buttons == mouse::Left);
    RawInput again{};
    d.take(again);
    CHECK(again.mouse_dx == 0.0f);                  // motion is consumed once
    CHECK(again.keys == a.keys);                    // held keys persist

    KeyMouseAccum acc;
    raw_keyboard(acc, vk::W, 0);
    raw_keyboard(acc, vk::Shift, 0);
    raw_mouse(acc, 0, rim::LeftDown, 12, 0);
    raw_mouse(acc, 0, 0, 8, 0);
    RawInput b{};
    acc.take(b);
    CHECK(b.keys == a.keys);
    CHECK(b.mouse_dx == a.mouse_dx);
    CHECK(b.buttons == a.buttons);
    raw_keyboard(acc, vk::W, 1);                    // RI_KEY_BREAK
    raw_mouse(acc, 0, rim::LeftUp | rim::RightDown, 0, 0);
    acc.take(b);
    CHECK(b.keys == key::Shift);
    CHECK(b.buttons == mouse::Right);
    // absolute mouse (remote desktop): consecutive samples are differenced
    KeyMouseAccum absm;
    raw_mouse(absm, rim::MoveAbsolute, 0, 32000, 32000);
    raw_mouse(absm, rim::MoveAbsolute, 0, 32320, 32000);
    absm.take(b);
    CHECK(b.mouse_dx == 10.0f);

    // both paths route to the same frame: sprint forward, left hand firing
    InputRouter r1, r2;
    r1.configure(*km);
    r2.configure(*km);
    const sim::CommandFrame f1 = r1.poll(a, 1.0f / 60.0f);
    acc.release_all();
    raw_keyboard(acc, vk::W, 0); raw_keyboard(acc, vk::Shift, 0);
    raw_mouse(acc, 0, rim::LeftDown, 20, 0);
    acc.take(b);
    const sim::CommandFrame f2 = r2.poll(b, 1.0f / 60.0f);
    CHECK(f1 == f2);
    CHECK(f1.move_z == 1.0f);
    CHECK(f1.sprint == 1);
    CHECK(f1.fire_left == 1);
    CHECK(f1.fire == 0);
}

TEST_CASE("loopback: virtual DualSense -> router -> output report -> device, USB and Bluetooth", "[transport][loopback]") {
    DeviceDatabase db;
    REQUIRE(db.load(kDbPath));
    for (Bus bus : {Bus::Usb, Bus::Bluetooth}) {
        INFO((bus == Bus::Usb ? "usb" : "bluetooth"));
        Loopback wire;
        DualSenseSession host;
        host.reset(Bus::Unknown, true);              // bus learned from the first report

        // device side: 3 reports - idle, forward+fire, venom (R3) held
        uint8_t rep[kDsInputBtSize];
        PadSnapshot idle;
        PadSnapshot fwd = forward_and_fire();
        PadSnapshot venom = fwd;
        venom.buttons = bit(w3c::R3);
        uint8_t seq = 0;
        for (const PadSnapshot* p : {&idle, &fwd, &venom}) {
            const uint32_t n = encode_dualsense_input(rep, *p, bus, seq++);
            REQUIRE(wire.to_host.push(rep, n));
        }

        DeviceDescriptor desc;
        desc.vid = SONY_VID; desc.pid = DUALSENSE_EDGE_PID; desc.bus = bus;
        std::snprintf(desc.name, sizeof desc.name, "DualSense Edge Wireless Controller");
        const DeviceProfile* prof = db.resolve(desc);
        REQUIRE(prof);
        REQUIRE(std::strcmp(prof->id, "dualsense-edge-playstation-5") == 0);
        InputRouter router;
        router.configure(*prof);

        sim::CommandFrame frames[3];
        uint8_t buf[128];
        size_t n = 0;
        for (int i = 0; i < 3; ++i) {
            REQUIRE(wire.to_host.pop(buf, sizeof buf, n));
            REQUIRE(host.feed(buf, n) == Decode::Ok);
            frames[i] = router.poll(host.state, 1.0f / 60.0f);
        }
        CHECK(host.bus == bus);
        CHECK(frames[0].fire == 0);
        CHECK(frames[0].move_z == 0.0f);
        CHECK(frames[1].fire == 1);
        CHECK(frames[1].move_z > 0.99f);
        CHECK(frames[2].venom == 1);

        // host -> device: the game state of frame 2 (Venom, carbine in the
        // right hand, 9 mm in the left, radio call live) becomes an output report
        ControllerState st;
        st.venom_active = frames[2].venom != 0;
        st.radio_window_active = true;
        st.tick = 0;
        const uint32_t out_n = host.build_output(st, ballistics::WeaponId::Suppressed9mm,
                                                 ballistics::WeaponId::Carbine800, {90, 200});
        REQUIRE(out_n == (bus == Bus::Usb ? 48u : 78u));
        REQUIRE(wire.to_device.push(host.last_out, out_n));

        REQUIRE(wire.to_device.pop(buf, sizeof buf, n));
        OutputView v;
        REQUIRE(parse_output_report(buf, n, v) == Decode::Ok);
        CHECK(v.bus == bus);
        CHECK(v.trigger_right[0] == 0x26);           // carbine: vibration effect
        CHECK(v.trigger_right[9] == 13);             // 13 Hz
        CHECK(v.trigger_left[0] == 0x25);            // 9 mm: weapon (sear) effect
        CHECK(v.led_g == 255);                       // Venom emerald at the pulse peak
        CHECK(v.led_r == 0);
        CHECK(v.mute_led == 0x02);                   // radio: mute LED pulse
        CHECK(v.motor_left == 90);
        CHECK(v.motor_right == 200);
        CHECK(v.valid0 == 0x0F);

        // Bluetooth: the sequence advances and a corrupted report is refused by
        // the device exactly as real firmware would
        if (bus == Bus::Bluetooth) {
            host.build_output(st, ballistics::WeaponId::Suppressed9mm, ballistics::WeaponId::Carbine800, {});
            REQUIRE(parse_output_report(host.last_out, 78, v) == Decode::Ok);
            CHECK(v.bt_seq == 1);
            uint8_t bad[78];
            std::memcpy(bad, host.last_out, 78);
            bad[20] ^= 1;
            CHECK(parse_output_report(bad, 78, v) == Decode::BadCrc);
        }
    }
}

TEST_CASE("the same intent through DualSense HID, XInput and evdev gives one CommandFrame", "[transport][autoconfig]") {
    DeviceDatabase db;
    REQUIRE(db.load(kDbPath));
    // DualSense over Bluetooth
    uint8_t rep[kDsInputBtSize];
    PadSnapshot p = forward_and_fire();
    p.buttons = bit(w3c::West);                      // crouch
    encode_dualsense_input(rep, p, Bus::Bluetooth);
    RawInput ds{};
    REQUIRE(decode_dualsense(rep, 78, false, ds) == Decode::Ok);
    // Xbox pad through XInput
    XInputGamepad g;
    g.thumb_ly = 32767; g.right_trigger = 255; g.buttons = xi::X;
    RawInput xb{};
    decode_xinput(g, xb);
    // Xbox pad through Linux xpad (letters) and evdev ranges -32768..32767
    EvdevDecoder e;
    e.configure(EvdevRole::Gamepad, FaceLabels::XboxLetters);
    for (uint16_t c : {ev::AbsX, ev::AbsY, ev::AbsRX, ev::AbsRY}) e.set_abs(c, -32768, 32767);
    e.set_abs(ev::AbsZ, 0, 1023);
    e.set_abs(ev::AbsRZ, 0, 1023);
    for (const EvdevEvent& ev_ : {EvdevEvent{ev::Abs, ev::AbsX, 0}, EvdevEvent{ev::Abs, ev::AbsY, -32768},
                                  EvdevEvent{ev::Abs, ev::AbsRX, 0}, EvdevEvent{ev::Abs, ev::AbsRY, 0},
                                  EvdevEvent{ev::Abs, ev::AbsRZ, 1023}, EvdevEvent{ev::Key, evk::BtnNorth, 1},
                                  EvdevEvent{ev::Syn, ev::SynReport, 0}})
        e.feed(ev_);
    RawInput lx{};
    e.take(lx);

    InputRouter r1, r2, r3;
    r1.configure(*db.find_id("dualsense-playstation-5"));
    r2.configure(*db.find_id("xbox-series"));
    r3.configure(*db.find_id("xbox-series"));
    const sim::CommandFrame a = r1.poll(ds, 1.0f / 60.0f);
    const sim::CommandFrame b = r2.poll(xb, 1.0f / 60.0f);
    const sim::CommandFrame c = r3.poll(lx, 1.0f / 60.0f);
    for (const sim::CommandFrame* f : {&a, &b, &c}) {
        CHECK(f->move_z > 0.99f);
        CHECK(std::fabs(f->move_x) < 0.02f);
        CHECK(f->fire == 1);
        CHECK(f->crouch == 1);
        CHECK(f->fire_left == 0);
    }
    // XInput and xpad describe the same physical pad: identical actions, aim
    // equal to within the 1/65535 difference between their stick encodings
    CHECK(b.fire == c.fire);
    CHECK(b.crouch == c.crouch);
    CHECK(std::fabs(b.move_z - c.move_z) < 1e-4f);
    CHECK(std::fabs(b.move_x - c.move_x) < 1e-4f);
    CHECK(xb.buttons == lx.buttons);                 // incl. the analog-derived R2 bit
}

#if defined(__linux__)
TEST_CASE("Linux evdev backend reads struct input_event from a real fd", "[transport][evdev][linux]") {
    int fds[2];
    REQUIRE(::pipe(fds) == 0);
    linux_io::EvdevDevice dev;
    dev.attach_fd(fds[0], EvdevRole::Gamepad, FaceLabels::Positional, true);
    dev.dec.set_abs(ev::AbsY, 0, 255);
    dev.dec.set_abs(ev::AbsRZ, 0, 255);
    struct input_event evs[4] = {};
    evs[0].type = EV_ABS; evs[0].code = ABS_Y; evs[0].value = 0;
    evs[1].type = EV_ABS; evs[1].code = ABS_RZ; evs[1].value = 255;
    evs[2].type = EV_KEY; evs[2].code = BTN_SOUTH; evs[2].value = 1;
    evs[3].type = EV_SYN; evs[3].code = SYN_REPORT; evs[3].value = 0;
    REQUIRE(::write(fds[1], evs, sizeof evs) == static_cast<ssize_t>(sizeof evs));
    CHECK(dev.pump() == 1);
    CHECK(dev.pump() == 0);                          // non-blocking: nothing queued, no hang
    RawInput in{};
    dev.dec.take(in);
    CHECK(in.axes[axis::LY] == -1.0f);
    CHECK(in.axes[axis::R2] == 1.0f);
    CHECK(in.buttons == (bit(w3c::South) | bit(w3c::R2)));
    ::close(fds[1]);
    dev.close();
    CHECK_FALSE(dev.is_open());
}

TEST_CASE("Linux hidraw backend: one report per read, output written back", "[transport][hidraw][linux]") {
    // SOCK_SEQPACKET keeps report boundaries exactly like a hidraw node
    int sv[2];
    REQUIRE(::socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) == 0);
    linux_io::HidrawDevice dev;
    dev.attach_fd(sv[0], Bus::Bluetooth, false, true);

    uint8_t rep[kDsInputBtSize];
    PadSnapshot a = forward_and_fire();
    PadSnapshot b;
    b.buttons = bit(w3c::North);
    encode_dualsense_input(rep, a, Bus::Bluetooth, 0);
    REQUIRE(::write(sv[1], rep, 78) == 78);
    encode_dualsense_input(rep, b, Bus::Bluetooth, 1);
    rep[30] ^= 0x10;                                 // this one is corrupted in flight
    REQUIRE(::write(sv[1], rep, 78) == 78);
    encode_dualsense_input(rep, b, Bus::Bluetooth, 2);
    REQUIRE(::write(sv[1], rep, 78) == 78);

    CHECK(dev.pump() == 2);
    CHECK(dev.session.bad_crc == 1);
    CHECK(dev.session.state.buttons == bit(w3c::North));

    ControllerState st;
    st.heat_tier = 6;
    REQUIRE(dev.send_output(st, ballistics::WeaponId::Grenade40mm, ballistics::WeaponId::Breacher12ga, {}) == 78);
    uint8_t got[128];
    const ssize_t n = ::read(sv[1], got, sizeof got);
    REQUIRE(n == 78);
    OutputView v;
    REQUIRE(parse_output_report(got, 78, v) == Decode::Ok);
    CHECK(v.led_r == 255);                           // top-tier crimson
    CHECK(v.trigger_left[0] == 0x21);                // grenade: feedback wall
    CHECK(v.trigger_right[0] == 0x25);               // breacher: sear break
    ::close(sv[1]);
    dev.close();
}

TEST_CASE("Linux inventory scan survives a host with no input nodes", "[transport][linux]") {
    linux_io::Inventory inv;
    // this container has no /dev/input; a scan must be clean, not crash or block
    const uint32_t n = inv.scan("/nonexistent-input-dir", "/nonexistent-dev-dir");
    CHECK(n == 0u);
    inv.close_all();
}
#endif
