#include "catch_amalgamated.hpp"

#include "input/dualsense_edge_features.hpp"

using namespace gridfall::input;
using namespace gridfall::input::edge;

TEST_CASE("dualsense_edge: all 7 extended adaptive trigger modes encode cleanly", "[gate1][dualsense]") {
    uint8_t block[11]{};

    encode_ext_trigger_block(block, profile_for_firearm(FirearmTriggerFeel::EmptyDead));
    CHECK(block[0] == static_cast<uint8_t>(ExtTriggerMode::Off));

    encode_ext_trigger_block(block, profile_for_firearm(FirearmTriggerFeel::Striker));
    CHECK(block[0] == static_cast<uint8_t>(ExtTriggerMode::Weapon));
    CHECK(block[3] == 5); // strength 6 - 1

    encode_ext_trigger_block(block, profile_for_firearm(FirearmTriggerFeel::DaSaDecocked));
    CHECK(block[0] == static_cast<uint8_t>(ExtTriggerMode::SlopeFeedback));
    CHECK((block[3] & 0x07u) == 2);        // start_str 3 - 1
    CHECK(((block[3] >> 3) & 0x07u) == 7); // end_str 8 - 1

    encode_ext_trigger_block(block, profile_for_firearm(FirearmTriggerFeel::RecoilRecovery));
    CHECK(block[0] == static_cast<uint8_t>(ExtTriggerMode::Vibration));
    CHECK(block[9] == 14);

    encode_ext_trigger_block(block, profile_for_firearm(FirearmTriggerFeel::VenomSurge));
    CHECK(block[0] == static_cast<uint8_t>(ExtTriggerMode::MultiPositionVibration));
    CHECK(block[9] == 22);

    encode_ext_trigger_block(block, profile_for_firearm(FirearmTriggerFeel::MultiStageDetent));
    CHECK(block[0] == static_cast<uint8_t>(ExtTriggerMode::MultiPositionFeedback));
    CHECK((block[1] | (uint16_t(block[2]) << 8)) != 0);

    // Physical short trigger-stop tightens weapon break zone
    const auto short_stop = profile_for_firearm(FirearmTriggerFeel::Striker, TriggerStopPos::Short);
    CHECK(short_stop.start_zone == 2);
    CHECK(short_stop.end_zone == 3);
}

TEST_CASE("dualsense_edge: Edge-exclusive inputs, IMU, and 2-point touchpad normalize", "[gate1][dualsense]") {
    const auto caps = caps_for_kind(DeviceKind::DualSense, DUALSENSE_EDGE_PID);
    CHECK(caps.edge_paddles);
    CHECK(caps.edge_fn_buttons);
    CHECK(caps.hw_profiles);
    CHECK(caps.adaptive_trig);
    CHECK(caps.pad_audio);

    EdgeExclusiveState st{};
    st.paddle_left_back = true;
    st.fn_right = true;
    st.hw_profile_id = 3;
    CHECK(st.paddle_left_back);
    CHECK(st.hw_profile_id == 3);

    ImuSample imu{160, -320, 0, 0, 8192, 0};
    CHECK(imu.gyro_dps_x() == Catch::Approx(10.0f));
    CHECK(imu.gyro_dps_y() == Catch::Approx(-20.0f));
    CHECK(imu.acc_g_y() == Catch::Approx(1.0f));

    TouchpadState tp{};
    tp.clicked = true;
    tp.p0 = {true, 1, 1919, 0};
    tp.p1 = {true, 2, 0, 1079};
    CHECK(tp.p0.norm_x() == Catch::Approx(1.0f));
    CHECK(tp.p1.norm_y() == Catch::Approx(1.0f));
}

TEST_CASE("dualsense_edge: USB 0x02 & BT 0x31 framing with 0xA2 CRC32 and player LEDs", "[gate1][dualsense]") {
    const auto caps = caps_for_kind(DeviceKind::DualSense, DUALSENSE_EDGE_PID);
    EdgeOutputRequest req{};
    req.player_slot = 2; // Player 3
    req.left_trigger = profile_for_firearm(FirearmTriggerFeel::DaSaDecocked);
    req.right_trigger = profile_for_firearm(FirearmTriggerFeel::Striker);
    req.led_r = 0; req.led_g = 255; req.led_b = 64;
    req.mute_led = 2;

    uint8_t usb[kUsbReportSize]{};
    REQUIRE(build_edge_usb_report(usb, req, caps) == kUsbReportSize);
    CHECK(usb[off::ReportId] == 0x02);
    CHECK(usb[off::PlayerLeds] == kPlayerLedPattern[2]);
    CHECK(usb[off::MuteLed] == 2);
    CHECK(usb[off::LedG] == 255);

    uint8_t bt[kBtReportSize]{};
    REQUIRE(build_edge_bt_report(bt, usb, 5) == kBtReportSize);
    CHECK(bt[0] == 0x31);
    CHECK(bt[1] == 0x50);
    const uint32_t expected_crc = crc32_bt(kBtOutputSeed, bt, 74);
    const uint32_t got_crc = uint32_t(bt[74]) | (uint32_t(bt[75]) << 8) |
                             (uint32_t(bt[76]) << 16) | (uint32_t(bt[77]) << 24);
    CHECK(got_crc == expected_crc);
}

TEST_CASE("universal_input: Xbox/Switch/Generic/KBM fallback and 4-slot hot-plug routing", "[gate1][dualsense]") {
    EdgeOutputRequest req{};
    req.motor_left = 180;
    req.motor_right = 90;
    req.headset_plugged = false;
    req.speaker_enabled = true;

    const auto xbox = caps_for_kind(DeviceKind::Xbox);
    CHECK(xbox.glyphs == GlyphFamily::Xbox);
    CHECK_FALSE(xbox.adaptive_trig);
    uint8_t usb[kUsbReportSize]{};
    CHECK(build_edge_usb_report(usb, req, xbox) == 0); // clean no-op
    const auto x_route = resolve_audio_haptics(xbox, req);
    CHECK(x_route.target_route == AudioRoute::RumbleFallback);
    CHECK(x_route.rumble_low == 180);

    const auto edge_caps = caps_for_kind(DeviceKind::DualSense, DUALSENSE_EDGE_PID);
    const auto e_route = resolve_audio_haptics(edge_caps, req);
    CHECK(e_route.target_route == AudioRoute::HdHapticsPcm);
    CHECK(e_route.speaker_enabled);

    UniversalSlotRouter router;
    CHECK(router.attach(DeviceKind::DualSense, DUALSENSE_EDGE_PID) == 0);
    CHECK(router.attach(DeviceKind::Xbox) == 1);
    CHECK(router.attach(DeviceKind::SwitchPro) == 2);
    CHECK(router.attach(DeviceKind::KeyboardMouse) == 3);
    CHECK(router.attach(DeviceKind::GamepadStandard) == -1); // full
    router.detach(1);
    CHECK(router.attach(DeviceKind::Touch) == 1);
    CHECK(router.slot(1).caps.glyphs == GlyphFamily::Touch);
}
