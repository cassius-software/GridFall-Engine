// ===========================================================================
//  input/input_router.hpp - the one place device input becomes player intent
//
//  RawInput (whatever the platform layer could read) -> sim::CommandFrame.
//  One router instance per player. It owns:
//    * the resolved DeviceProfile (which physical input means which semantic one)
//    * the aim accumulators (yaw/pitch) shared by every scheme
//    * the touch layout, floating stick and drag-look state
//    * the XR gaze/pinch state
//
//  Design rules that make "auto-configured" true rather than aspirational:
//    1. No scheme may invent an action the simulation cannot consume; every
//       adapter writes the same 12 CommandFrame fields.
//    2. Losing a device never leaves a held input stuck: configure() and
//       release_all() clear every latch and zero the frame.
//    3. Rising-edge actions (swap / mount / interact) latch per device poll,
//       so a 120 Hz pad and a 60 Hz tick cannot double-fire them.
//    4. The router is deterministic: same input sequence, same CommandFrame
//       sequence, no wall clock, no RNG. That is what the routing golden test
//       pins, and the JS Controls Lab reproduces it bit for bit.
//
//  Nothing here opens a HID handle: the platform transports live in
//  transport.hpp (decoders), transport_linux.hpp (evdev/hidraw) and
//  transport_win32.hpp (WM_INPUT/XInput/HID), and all of them produce the
//  RawInput this router consumes.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cmath>

#include "devices.hpp"
#include "touch.hpp"
#include "../sim/command_frame.hpp"

namespace gridfall::input {

// ---------------------------------------------------------------------------
//  virtual keyboard bits (adapter-independent, so the router stays testable)
// ---------------------------------------------------------------------------
namespace key {
enum : uint16_t {
    W = 1u << 0, A = 1u << 1, S = 1u << 2, D = 1u << 3,
    Q = 1u << 4, E = 1u << 5, R = 1u << 6, F = 1u << 7,
    Space = 1u << 8, Ctrl = 1u << 9, Shift = 1u << 10, Alt = 1u << 11,
    V = 1u << 12, Tab = 1u << 13, Esc = 1u << 14, G = 1u << 15,
};
} // namespace key

struct TouchPointIn {
    uint32_t id = 0;
    float    x = 0.0f, y = 0.0f;
    uint8_t  phase = 0;    // 0 down, 1 move, 2 up/cancel
};

// One poll of a device, already decoded from its transport.
struct RawInput {
    DeviceKind kind = DeviceKind::Unknown;
    uint32_t   buttons = 0;                 // physical buttons, bit = index
    float      axes[kMaxAxes] = {};
    float      gyro[3] = {};                // rad/s, body frame
    float      accel[3] = {};               // m/s^2
    float      mouse_dx = 0.0f, mouse_dy = 0.0f;
    uint16_t   keys = 0;

    uint8_t      pointer_count = 0;
    TouchPointIn pointer[8] = {};
    float        screen_w = 0.0f, screen_h = 0.0f;

    // XR (visionOS-style indirect input)
    uint8_t pinch = 0;            // right-hand thumb-index pinch active
    uint8_t pinch_left = 0;       // left-hand pinch  -> left-hand weapon
    uint8_t pinch_count = 0;      // taps completed this poll
    float   gaze_yaw = 0.0f, gaze_pitch = 0.0f;
    float   hand_x = 0.0f, hand_y = 0.0f, hand_z = 0.0f;   // wrist relative to head
};

struct RouterConfig {
    float fire_press = 0.35f;     // analog trigger engage
    float fire_release = 0.25f;   // hysteresis
    float mouse_sens = 0.0022f;   // rad/px
    float gyro_gain = 1.0f;       // rad/s -> rad/s
    float gyro_dead = 0.03f;      // rad/s
    float touch_look_sens = 0.0028f;
    float xr_move_scale = 6.0f;   // hand metres -> -1..1
    float xr_move_dead = 0.012f;
    bool  gyro_aim = true;
};

class InputRouter {
public:
    // ---- lifecycle --------------------------------------------------------
    void configure(const DeviceProfile& p) noexcept {
        prof_ = &p;
        release_all();
        stick_cfg_.dead_in = p.deadzone_in;
        stick_cfg_.dead_out = p.deadzone_out;
        stick_cfg_.curve = 2.0f;
        look_cfg_.sensitivity = (p.scheme == Scheme::Touch) ? cfg_.touch_look_sens : cfg_.mouse_sens;
        look_cfg_.max_pitch = 1.40f;
        yaw_ = 0.0f;
        pitch_ = 0.0f;
    }

    void release_all() noexcept {
        prev_buttons_ = 0;
        frame_ = sim::CommandFrame{};
        stick_end(stick_);
        look_end(look_);
        prev_pinch_ = 0;
        pinch_ticks_ = 0;
        fire_l_ = fire_r_ = 0.0f;
        for (uint8_t& b : touch_latch_) b = 0;
        for (uint8_t& o : touch_owner_) o = 0xFF;
        prev_keys_ = 0;
    }

    void set_layout(const TouchLayout& L) noexcept { layout_ = L; has_layout_ = true; }
    [[nodiscard]] const TouchLayout& layout() const noexcept { return layout_; }
    [[nodiscard]] const DeviceProfile* profile() const noexcept { return prof_; }
    [[nodiscard]] sim::CommandFrame frame() const noexcept { return frame_; }
    [[nodiscard]] float yaw() const noexcept { return yaw_; }
    [[nodiscard]] float pitch() const noexcept { return pitch_; }
    [[nodiscard]] RouterConfig& config() noexcept { return cfg_; }

    // ---- the poll ---------------------------------------------------------
    sim::CommandFrame poll(const RawInput& in, float dt) noexcept {
        if (dt < 0.0f) dt = 0.0f;
        if (dt > 0.1f) dt = 0.1f;                 // a stalled frame must not teleport the view
        frame_ = sim::CommandFrame{};
        if (!prof_) return frame_;

        switch (prof_->scheme) {
            case Scheme::KeyMouse: poll_keymouse(in, dt); break;
            case Scheme::Touch:    poll_touch(in, dt);    break;
            case Scheme::Xr:       poll_xr(in, dt);       break;
            default:               poll_gamepad(in, dt);  break;
        }
        frame_.aim_yaw = yaw_;
        frame_.aim_pitch = pitch_;
        prev_buttons_ = in.buttons;
        return frame_;
    }

private:
    // ---- helpers ----------------------------------------------------------
    [[nodiscard]] bool held(uint8_t semantic) const noexcept {
        const Binding& b = prof_->buttons[semantic];
        if (b.src == Src::Button) return ((prev_buttons_ | cur_buttons_) >> b.index & 1u) != 0;
        return false;
    }
    [[nodiscard]] bool pressed_edge(uint8_t semantic) noexcept {
        const Binding& b = prof_->buttons[semantic];
        if (b.src != Src::Button) return false;
        const uint32_t bit = 1u << b.index;
        return (cur_buttons_ & bit) != 0 && (prev_buttons_ & bit) == 0;
    }
    [[nodiscard]] float axis_value(uint8_t semantic, const RawInput& in) const noexcept {
        const Binding& b = prof_->buttons[semantic];
        if (b.src == Src::AxisPlus) {
            const uint8_t a = prof_->axis_map[b.index < kMaxAxes ? b.index : 0];
            const float v = a < kMaxAxes ? in.axes[a] : 0.0f;
            return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
        }
        if (b.src == Src::Button) return (cur_buttons_ >> b.index & 1u) != 0 ? 1.0f : 0.0f;
        return 0.0f;
    }
    void apply_move(float x, float y) noexcept {      // y is screen-down
        frame_.move_x = x;
        frame_.move_z = -y;
    }
    // d_right is a screen-space turn: positive = look RIGHT (mouse right, stick
    // right, touch drag right, controller turned clockwise). The simulation's
    // yaw is a right-hand rotation about +Y - facing (sin yaw, 0, cos yaw), so
    // a larger yaw turns LEFT - hence the minus. (Before this was explicit the
    // router added d_right straight to yaw, and every look device turned the
    // camera the wrong way in the studio.)
    void add_look(float d_right, float d_pitch) noexcept {
        yaw_ -= d_right;
        pitch_ += d_pitch;
        if (yaw_ > 3.14159265f) yaw_ -= 6.28318531f;
        if (yaw_ < -3.14159265f) yaw_ += 6.28318531f;
        const float mp = look_cfg_.max_pitch;
        if (pitch_ > mp) pitch_ = mp;
        if (pitch_ < -mp) pitch_ = -mp;
    }
    void read_actions(const RawInput& in) noexcept {
        cur_buttons_ = in.buttons;
        // analog triggers with hysteresis
        const float r2 = axis_value(sem::R2, in);
        const float l2 = axis_value(sem::L2, in);
        const float thr_in = cfg_.fire_press, thr_out = cfg_.fire_release;
        fire_r_ = (fire_r_ > 0.0f) ? (r2 > thr_out ? 1.0f : 0.0f) : (r2 > thr_in ? 1.0f : 0.0f);
        fire_l_ = (fire_l_ > 0.0f) ? (l2 > thr_out ? 1.0f : 0.0f) : (l2 > thr_in ? 1.0f : 0.0f);
        frame_.fire = fire_r_ > 0.0f ? 1u : 0u;
        frame_.fire_left = fire_l_ > 0.0f ? 1u : 0u;
        frame_.swap     = pressed_edge(sem::North) ? 1u : 0u;
        frame_.crouch   = held(sem::West) ? 1u : 0u;
        frame_.sprint   = held(sem::L3) ? 1u : 0u;
        frame_.venom    = held(sem::R3) || held(sem::L1) ? 1u : 0u;
        frame_.mount    = pressed_edge(sem::Back) ? 1u : 0u;
        frame_.interact = pressed_edge(sem::Start) ? 1u : 0u;
    }

    // ---- gamepad ----------------------------------------------------------
    void poll_gamepad(const RawInput& in, float dt) noexcept {
        read_actions(in);
        const uint8_t lx = prof_->axis_map[0], ly = prof_->axis_map[1];
        const uint8_t rx = prof_->axis_map[2], ry = prof_->axis_map[3];
        float mx = 0.0f, my = 0.0f;
        stick_axis(in.axes[lx], in.axes[ly], mx, my);
        apply_move(mx, my);

        float lkx = 0.0f, lky = 0.0f;
        stick_axis(in.axes[rx], in.axes[ry], lkx, lky);
        float d_pitch = -lky * prof_->look_speed * dt;
        if (prof_->invert_y) d_pitch = -d_pitch;
        add_look(lkx * prof_->look_speed * dt, d_pitch);

        if (cfg_.gyro_aim && (prof_->features & feat::Gyro)) {
            float gy = in.gyro[1], gx = in.gyro[0];
            if (std::fabs(gy) < cfg_.gyro_dead) gy = 0.0f;
            if (std::fabs(gx) < cfg_.gyro_dead) gx = 0.0f;
            // Pad frame (SDL's, which the HID decoder follows): X right, Y up, Z
            // toward the player, rates right-handed. +gy turns the pad LEFT, which
            // is a larger world yaw; +gx tips the nose UP, which is look up.
            add_look(-gy * cfg_.gyro_gain * dt, gx * cfg_.gyro_gain * dt * (prof_->invert_y ? -1.0f : 1.0f));
        }
    }

    void stick_axis(float ax, float ay, float& out_x, float& out_y) const noexcept {
        float x = ax, y = ay;
        // some pads report triggers inside the stick axes; clamps keep that safe
        if (x < -1.0f) x = -1.0f;
        if (x > 1.0f) x = 1.0f;
        if (y < -1.0f) y = -1.0f;
        if (y > 1.0f) y = 1.0f;
        const float m = std::sqrt(x * x + y * y);
        if (m < prof_->deadzone_in) { out_x = 0.0f; out_y = 0.0f; return; }
        float t = (m - prof_->deadzone_in) / (1.0f - prof_->deadzone_in);
        if (t > 1.0f) t = 1.0f;
        t = t * t;                                  // quadratic response
        out_x = (x / m) * t;
        out_y = (y / m) * t;
    }

    // ---- keyboard + mouse -------------------------------------------------
    void poll_keymouse(const RawInput& in, float dt) noexcept {
        (void)dt;
        cur_buttons_ = in.buttons;
        float mx = ((in.keys & key::D) ? 1.0f : 0.0f) - ((in.keys & key::A) ? 1.0f : 0.0f);
        float mz = ((in.keys & key::W) ? 1.0f : 0.0f) - ((in.keys & key::S) ? 1.0f : 0.0f);
        // diagonal keys must not move faster than cardinal ones (the classic
        // per-axis bug) - clamp the *vector* length, like the touch stick does
        const float mag = std::sqrt(mx * mx + mz * mz);
        if (mag > 1.0f) { mx /= mag; mz /= mag; }
        apply_move(mx, -mz);
        add_look(in.mouse_dx * cfg_.mouse_sens, -in.mouse_dy * cfg_.mouse_sens);
        // mouse buttons arrive in `buttons` (bit 0 left, bit 1 right) from every
        // transport: left button = left hand, right button = right hand, the
        // same split as the studio and the L2/R2 triggers
        frame_.fire       = ((in.keys & key::Space) || (in.buttons & 2u)) ? 1u : 0u;
        frame_.fire_left  = ((in.keys & key::Ctrl)  || (in.buttons & 1u)) ? 1u : 0u;
        frame_.sprint     = (in.keys & key::Shift) ? 1u : 0u;
        frame_.crouch     = (in.keys & key::Alt)   ? 1u : 0u;
        frame_.venom      = (in.keys & key::V)     ? 1u : 0u;
        const uint16_t edge = static_cast<uint16_t>(in.keys & ~prev_keys_);
        frame_.swap     = (edge & key::Q) ? 1u : 0u;
        frame_.mount    = (edge & key::F) ? 1u : 0u;
        frame_.interact = (edge & key::E) ? 1u : 0u;
        prev_keys_ = in.keys;
    }

    // ---- touchscreen ------------------------------------------------------
    void poll_touch(const RawInput& in, float dt) noexcept {
        (void)dt;
        if (!has_layout_ || layout_.screen_w != in.screen_w || layout_.screen_h != in.screen_h) {
            // screen size or orientation changed: regenerate the layout
            layout_ = make_touch_layout(in.screen_w, in.screen_h, layout_.insets, layout_.left_handed);
            has_layout_ = true;
            stick_end(stick_);
            look_end(look_);
        }
        stick_cfg_.radius_px = layout_.stick_radius_px;

        uint32_t button_holds = 0;
        bool fired = false, fired_l = false;
        for (uint8_t i = 0; i < in.pointer_count && i < 8; ++i) {
            const TouchPointIn& p = in.pointer[i];
            if (p.phase == 2) {   // up / cancel
                if (stick_.active && p.id == stick_.pointer_id) stick_end(stick_);
                if (look_.active && p.id == look_.pointer_id) look_end(look_);
                // release only the buttons this pointer was holding - a second
                // finger lifting must not cancel the first finger's fire
                for (uint8_t b = 0; b < static_cast<uint8_t>(TouchButton::Count); ++b) {
                    if (touch_owner_[b] == 0xFF) continue;
                    if (static_cast<uint8_t>(p.id) == touch_owner_[b]) { touch_latch_[b] = 0; touch_owner_[b] = 0xFF; }
                }
                continue;
            }
            if (p.phase == 0) {
                // Buttons sit *on top of* the look surface, so they are tested
                // first: a thumb that lands on FIRE must fire, not start a drag.
                bool hit_button = false;
                for (uint8_t b = 0; b < static_cast<uint8_t>(TouchButton::Count); ++b) {
                    if (layout_.button[b].contains(p.x, p.y)) {
                        touch_latch_[b] = 1;
                        touch_owner_[b] = static_cast<uint8_t>(p.id);
                        hit_button = true;
                        break;
                    }
                }
                if (hit_button) continue;
                if (layout_.stick_zone.contains(p.x, p.y) && !stick_.active) {
                    stick_begin(stick_, stick_cfg_, p.x, p.y, p.id);
                    continue;
                }
                if (layout_.look_zone.contains(p.x, p.y) && !look_.active) {
                    look_begin(look_, p.x, p.y, p.id);
                    continue;
                }
            } else {   // move
                stick_move(stick_, stick_cfg_, p.x, p.y, p.id);
                look_move(look_, p.x, p.y, p.id);
            }
        }
        apply_move(stick_.x, stick_.y);
        float dy, dp;
        look_take(look_, look_cfg_, dy, dp);
        add_look(dy, dp);

        const auto latched = [&](TouchButton b) { return touch_latch_[static_cast<uint32_t>(b)] != 0; };
        fired   = latched(TouchButton::Fire);
        fired_l = latched(TouchButton::FireLeft);
        frame_.fire      = fired ? 1u : 0u;
        frame_.fire_left = fired_l ? 1u : 0u;
        frame_.crouch    = latched(TouchButton::Crouch) ? 1u : 0u;
        frame_.sprint    = latched(TouchButton::Sprint) ? 1u : 0u;
        frame_.venom     = latched(TouchButton::Venom) ? 1u : 0u;
        // touch buttons are momentary: rising edge on the latch transition
        frame_.swap     = (latched(TouchButton::Swap) && !prev_touch_swap_) ? 1u : 0u;
        frame_.mount    = (latched(TouchButton::Mount) && !prev_touch_mount_) ? 1u : 0u;
        frame_.interact = (latched(TouchButton::Interact) && !prev_touch_interact_) ? 1u : 0u;
        prev_touch_swap_ = latched(TouchButton::Swap);
        prev_touch_mount_ = latched(TouchButton::Mount);
        prev_touch_interact_ = latched(TouchButton::Interact);
        (void)button_holds;
    }

    // ---- XR (visionOS-style eyes + hands, or a 6DoF spatial controller) ----
    //
    //  visionOS gives apps an indirect input model: the eye ray is the pointer
    //  and a pinch is the click. There is no second analog stick, so the gesture
    //  set has to cover every action the simulation consumes:
    //
    //    gaze                      aim
    //    right pinch               fire      (right-hand weapon)
    //    left pinch                fire_left (left-hand weapon)
    //    double pinch              swap hands
    //    triple pinch              interact
    //    pinch held > 0.6 s        venom
    //    hand pushed forward       sprint
    //    hand lowered              crouch
    //    hand held high + pinch    mount
    //    wrist offset from head    move
    //
    //  A 6DoF spatial controller (PSVR2 Sense) arrives on the same path with
    //  its own sticks; it only needs the pose, not the gestures.
    void poll_xr(const RawInput& in, float dt) noexcept {
        yaw_ = in.gaze_yaw;
        pitch_ = in.gaze_pitch;
        const float mp = look_cfg_.max_pitch;
        if (pitch_ > mp) pitch_ = mp;
        if (pitch_ < -mp) pitch_ = -mp;

        float hx = in.hand_x, hy = in.hand_y;
        if (std::fabs(hx) < cfg_.xr_move_dead) hx = 0.0f;
        if (std::fabs(hy) < cfg_.xr_move_dead) hy = 0.0f;
        apply_move(clamp1(hx * cfg_.xr_move_scale), -clamp1(hy * cfg_.xr_move_scale));

        frame_.fire      = in.pinch ? 1u : 0u;
        frame_.fire_left = in.pinch_left ? 1u : 0u;

        if (in.pinch) { pinch_ticks_ += static_cast<uint32_t>(dt * 60.0f) + 1u; }
        else          { pinch_ticks_ = 0u; }

        const uint8_t taps = in.pinch_count;
        frame_.swap     = (taps == 2) ? 1u : 0u;
        frame_.interact = (taps == 3) ? 1u : 0u;
        frame_.mount    = (in.pinch && in.hand_z > 0.25f && in.hand_y > 0.10f) ? 1u : 0u;
        frame_.crouch   = (in.hand_y < -0.25f) ? 1u : 0u;
        frame_.sprint   = (!frame_.crouch && in.hand_z > 0.30f) ? 1u : 0u;
        frame_.venom    = (pinch_ticks_ > 36u) ? 1u : 0u;     // 0.6 s hold at 60 Hz
        prev_pinch_ = in.pinch;
    }

    static float clamp1(float v) noexcept { return v > 1.0f ? 1.0f : (v < -1.0f ? -1.0f : v); }

    // ---- state ------------------------------------------------------------
    const DeviceProfile* prof_ = nullptr;
    RouterConfig   cfg_{};
    sim::CommandFrame frame_{};
    float yaw_ = 0.0f, pitch_ = 0.0f;
    uint32_t cur_buttons_ = 0, prev_buttons_ = 0;
    uint16_t prev_keys_ = 0;
    float fire_l_ = 0.0f, fire_r_ = 0.0f;
    StickState stick_{};
    StickConfig stick_cfg_{};
    LookState look_{};
    LookConfig look_cfg_{};
    TouchLayout layout_{};
    bool has_layout_ = false;
    uint8_t touch_latch_[static_cast<uint32_t>(TouchButton::Count)] = {};
    uint8_t touch_owner_[static_cast<uint32_t>(TouchButton::Count)] = {0xFF, 0xFF, 0xFF, 0xFF,
                                                                      0xFF, 0xFF, 0xFF, 0xFF};
    bool prev_touch_swap_ = false, prev_touch_mount_ = false, prev_touch_interact_ = false;
    uint8_t prev_pinch_ = 0;
    uint32_t pinch_ticks_ = 0;
};

} // namespace gridfall::input
