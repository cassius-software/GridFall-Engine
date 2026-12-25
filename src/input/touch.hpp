// ===========================================================================
//  input/touch.hpp - touchscreen controls: layout generation + stick maths (M3)
//
//  Everything here is pure arithmetic on plain structs, so it is unit-testable
//  on a machine with no touchscreen. The rules encoded below are the consensus
//  from the platform HIGs and from shipping mobile shooters:
//
//    * Apple HIG: 44x44 pt minimum hit target; Material: 48x48 dp.
//    * Keep live hit regions off the outer ~24 px: on iOS an edge swipe is the
//      system back gesture and cannot be disabled.
//    * Floating (dynamic-origin) stick is the better default for action games:
//      the base appears where the thumb lands inside the movement zone.
//    * Radial dead zone 10-18 % with hysteresis (exit < enter) so the stick
//      does not chatter at the boundary.
//    * Normalise the vector's magnitude, never the axes independently -
//      per-axis clamping is the classic "diagonals are faster" bug.
//    * Quadratic (or steeper) response curve: fine control near centre, full
//      speed at the rim.
//    * Safe areas via insets (notch, Dynamic Island, home indicator, rounded
//      corners) so no button lands under the system UI.
//
//  Layout is generated *from data* (screen size, insets, handedness, scale) and
//  validated by layout_valid(), which the test suite calls for every reference
//  device in both handedness modes.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cmath>

namespace gridfall::input {

struct Insets { float left = 0.0f, top = 0.0f, right = 0.0f, bottom = 0.0f; };

struct Rect {
    float x = 0.0f, y = 0.0f, w = 0.0f, h = 0.0f;

    [[nodiscard]] bool contains(float px, float py) const noexcept {
        return px >= x && px <= x + w && py >= y && py <= y + h;
    }
    [[nodiscard]] bool overlaps(const Rect& o) const noexcept {
        return !(x + w <= o.x || o.x + o.w <= x || y + h <= o.y || o.y + o.h <= y);
    }
    [[nodiscard]] float area() const noexcept { return w * h; }
};

enum class TouchButton : uint8_t {
    Fire = 0, FireLeft, Swap, Crouch, Sprint, Venom, Mount, Interact, Count
};

struct TouchLayout {
    Rect     stick_zone;
    Rect     look_zone;
    Rect     button[static_cast<uint32_t>(TouchButton::Count)];
    float    stick_radius_px = 72.0f;
    float    min_target_px = 44.0f;
    bool     left_handed = false;
    Insets   insets;
    float    screen_w = 0.0f, screen_h = 0.0f;
};

// ---------------------------------------------------------------------------
//  Layout generation
//
//  Design (in screen space, origin top-left, y down):
//    - movement zone: the thumb-side 44 % of the width, bottom 62 % of the
//      usable height; a floating stick is born wherever the thumb lands there.
//    - look zone: everything else (the opposite side), so a drag anywhere on
//      that side turns the camera with no dead pixels.
//    - action buttons: a thumb arc in the movement-opposite bottom corner,
//      primary fire largest, each at least min_target_px, spaced by 12 px.
// ---------------------------------------------------------------------------
[[nodiscard]] inline TouchLayout make_touch_layout(float screen_w, float screen_h,
                                                   Insets insets, bool left_handed,
                                                   float min_target_px = 44.0f,
                                                   float display_scale = 1.0f) noexcept {
    TouchLayout L{};
    L.screen_w = screen_w;
    L.screen_h = screen_h;
    L.insets = insets;
    L.left_handed = left_handed;
    L.min_target_px = min_target_px > 0.0f ? min_target_px : 44.0f;

    const float scale = display_scale > 0.0f ? display_scale : 1.0f;
    const float edge = 24.0f * scale;          // iOS back-swipe / system gesture margin
    const float x0 = insets.left + edge;
    const float y0 = insets.top + edge;
    const float x1 = screen_w - insets.right - edge;
    const float y1 = screen_h - insets.bottom - edge;
    const float W = (x1 - x0) > 1.0f ? (x1 - x0) : 1.0f;
    const float H = (y1 - y0) > 1.0f ? (y1 - y0) : 1.0f;

    const float zone_w = W * 0.38f;
    const float zone_h = H * 0.62f;
    if (!left_handed) {
        L.stick_zone = Rect{x0, y1 - zone_h, zone_w, zone_h};
        L.look_zone  = Rect{x0 + zone_w, y0, W - zone_w, H};
    } else {
        L.stick_zone = Rect{x1 - zone_w, y1 - zone_h, zone_w, zone_h};
        L.look_zone  = Rect{x0, y0, W - zone_w, H};
    }
    L.stick_radius_px = zone_w * 0.34f;

    // ---- action arc -------------------------------------------------------
    // A 3x3 grid in the thumb-opposite corner; cells never overlap. The primary
    // fire button is the largest, but the whole grid has to fit the safe rect,
    // so the size multiplier steps down on narrow screens - never below the
    // platform minimum.
    const float m = L.min_target_px;
    float k = 1.55f, gap = 12.0f * scale;
    float big = m * k, mid = m * 1.15f, sml = m;
    float need_w = big + mid + sml + 2.0f * gap;
    const float avail_w = W - zone_w;              // the non-stick side
    if (need_w > avail_w) { k = 1.35f; gap = 10.0f * scale; }
    big = m * k;
    need_w = big + mid + sml + 2.0f * gap;
    if (need_w > avail_w) { k = 1.15f; gap = 8.0f * scale; }
    big = m * k;
    need_w = big + mid + sml + 2.0f * gap;
    if (need_w > avail_w) { k = 1.0f; gap = 6.0f * scale; }
    big = m * k;
    need_w = big + mid + sml + 2.0f * gap;

    const float bx0 = left_handed ? x0 : (x1 - need_w);

    // Cumulative offsets from the outer corner. Index 2 sits hard against the
    // corner, 1 and 0 step inwards; widths/heights follow the cell's own size,
    // so cells are disjoint by construction (big+gap+mid+gap+sml == need_w).
    const float col[3] = {big + gap + mid + gap, big + gap, 0.0f};
    const float cw[3]  = {sml, mid, big};
    const float ch[3]  = {sml, mid, big};
    const float row[3] = {big + gap + mid + gap, big + gap, 0.0f};  // same ladder, vertically

    const auto place = [&](TouchButton b, int c, int r) {
        const float ox = left_handed ? col[c] : (need_w - col[c] - cw[c]);
        const float oy = y1 - row[r] - ch[r];
        L.button[static_cast<uint32_t>(b)] = Rect{bx0 + ox, oy, cw[c], ch[r]};
    };
    place(TouchButton::Fire,       2, 2);   // outer-bottom corner: the thumb rest
    place(TouchButton::FireLeft,   1, 2);
    place(TouchButton::Swap,       2, 1);
    place(TouchButton::Crouch,     1, 1);
    place(TouchButton::Sprint,     0, 2);
    place(TouchButton::Venom,      0, 1);
    place(TouchButton::Mount,      1, 0);
    place(TouchButton::Interact,   0, 0);

    for (Rect& b : L.button) {
        if (b.x < x0) b.x = x0;
        if (b.y < y0) b.y = y0;
        if (b.x + b.w > x1) b.x = x1 - b.w;
        if (b.y + b.h > y1) b.y = y1 - b.h;
    }
    return L;
}

// ---------------------------------------------------------------------------
//  layout_valid - the mechanical definition of "correctly configured".
//  Every button must be fully inside the safe rect, at least min_target_px in
//  both axes, outside the stick zone's top half (so a stick drag never hits a
//  button) and not overlapping any other button.
// ---------------------------------------------------------------------------
[[nodiscard]] inline bool layout_valid(const TouchLayout& L, const char*& why) noexcept {
    const float edge = 24.0f;
    const float x0 = L.insets.left + edge, y0 = L.insets.top + edge;
    const float x1 = L.screen_w - L.insets.right - edge, y1 = L.screen_h - L.insets.bottom - edge;
    for (uint32_t i = 0; i < static_cast<uint32_t>(TouchButton::Count); ++i) {
        const Rect& b = L.button[i];
        if (b.w < L.min_target_px - 0.5f || b.h < L.min_target_px - 0.5f) { why = "target below HIG minimum"; return false; }
        if (b.x < x0 - 0.5f || b.y < y0 - 0.5f || b.x + b.w > x1 + 0.5f || b.y + b.h > y1 + 0.5f) {
            why = "button outside the safe area"; return false;
        }
        for (uint32_t j = i + 1; j < static_cast<uint32_t>(TouchButton::Count); ++j)
            if (b.overlaps(L.button[j])) { why = "buttons overlap"; return false; }
        if (b.overlaps(L.stick_zone)) { why = "button inside the movement zone"; return false; }
    }
    if (L.stick_zone.w <= 0.0f || L.stick_zone.h <= 0.0f) { why = "empty movement zone"; return false; }
    if (L.stick_zone.overlaps(L.look_zone)) { why = "movement and look zones overlap"; return false; }
    why = "ok";
    return true;
}

// ---------------------------------------------------------------------------
//  Floating stick with radial deadzone + hysteresis + response curve
// ---------------------------------------------------------------------------
struct StickConfig {
    float radius_px = 72.0f;
    float dead_in = 0.14f;    // engage threshold (fraction of radius)
    float dead_out = 0.10f;   // disengage threshold
    float curve = 2.0f;       // output = t^curve
    uint8_t snap8 = 0;        // optional 8-way snapping for menu-ish movement
};

struct StickState {
    uint32_t pointer_id = 0xFFFFFFFFu;
    float origin_x = 0.0f, origin_y = 0.0f;
    float x = 0.0f, y = 0.0f;      // -1..1, screen axes (y down)
    uint8_t active = 0;
    uint8_t engaged = 0;           // past the dead zone at least once
};

inline void stick_end(StickState& s) noexcept {
    s.pointer_id = 0xFFFFFFFFu;
    s.x = 0.0f;
    s.y = 0.0f;
    s.active = 0;
    s.engaged = 0;
}

inline void stick_begin(StickState& s, const StickConfig& c, float px, float py, uint32_t id) noexcept {
    s.pointer_id = id;
    s.origin_x = px;
    s.origin_y = py;
    s.x = 0.0f;
    s.y = 0.0f;
    s.active = 1;
    s.engaged = 0;
    (void)c;
}

// Returns true if this pointer owns the stick.
inline bool stick_move(StickState& s, const StickConfig& c, float px, float py, uint32_t id) noexcept {
    if (!s.active || id != s.pointer_id) return false;
    float dx = px - s.origin_x;
    float dy = py - s.origin_y;
    const float m = std::sqrt(dx * dx + dy * dy);
    const float r = c.radius_px > 1.0f ? c.radius_px : 1.0f;
    const float norm = m / r;

    // hysteresis: engage above dead_in, release below dead_out
    if (!s.engaged && norm > c.dead_in) s.engaged = 1;
    if (s.engaged && norm < c.dead_out) s.engaged = 0;

    if (!s.engaged || m < 1e-4f) {
        s.x = 0.0f;
        s.y = 0.0f;
        return true;
    }
    // Rescale the live band to [0..1]. Once engaged the band starts at the
    // *exit* threshold, so the stick keeps giving a small, continuous output
    // while the thumb sits between dead_out and dead_in instead of snapping to
    // zero and chattering at the boundary.
    const float zero = s.engaged ? c.dead_out : c.dead_in;
    float t = (norm - zero) / (1.0f - zero);
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    // exponent by repeated multiply for the common curves so the C++ and the
    // JS Controls Lab agree bit for bit (libm pow is not bit-identical)
    if (c.curve >= 2.9f && c.curve <= 3.1f)      t = t * t * t;
    else if (c.curve >= 1.9f && c.curve <= 2.1f) t = t * t;
    else if (c.curve > 0.1f && (c.curve < 0.9f || c.curve > 1.1f)) t = std::pow(t, c.curve);

    float ux = dx / m, uy = dy / m;
    if (c.snap8) {
        const float ang = std::atan2(uy, ux);
        const float step = 6.28318530718f / 8.0f;
        const float snapped = std::round(ang / step) * step;
        ux = std::cos(snapped);
        uy = std::sin(snapped);
    }
    s.x = ux * t;
    s.y = uy * t;
    return true;
}

// ---------------------------------------------------------------------------
//  Drag-to-look on the opposite half of the screen
// ---------------------------------------------------------------------------
struct LookConfig {
    float sensitivity = 0.0028f;  // radians per pixel
    float max_pitch = 1.35f;
    float smoothing = 0.0f;       // 0 = raw (deterministic), 1 = fully smoothed
};

struct LookState {
    uint32_t pointer_id = 0xFFFFFFFFu;
    float last_x = 0.0f, last_y = 0.0f;
    float acc_x = 0.0f, acc_y = 0.0f;   // pixels accumulated since last sample
    uint8_t active = 0;
};

inline void look_end(LookState& s) noexcept { s.pointer_id = 0xFFFFFFFFu; s.active = 0; }

inline void look_begin(LookState& s, float px, float py, uint32_t id) noexcept {
    s.pointer_id = id;
    s.last_x = px;
    s.last_y = py;
    s.acc_x = 0.0f;
    s.acc_y = 0.0f;
    s.active = 1;
}

inline bool look_move(LookState& s, float px, float py, uint32_t id) noexcept {
    if (!s.active || id != s.pointer_id) return false;
    s.acc_x += px - s.last_x;
    s.acc_y += py - s.last_y;
    s.last_x = px;
    s.last_y = py;
    return true;
}

// Consume the accumulated drag as a yaw/pitch delta.
inline void look_take(LookState& s, const LookConfig& c, float& d_yaw, float& d_pitch) noexcept {
    d_yaw = s.acc_x * c.sensitivity;
    d_pitch = -s.acc_y * c.sensitivity;
    s.acc_x = 0.0f;
    s.acc_y = 0.0f;
}

} // namespace gridfall::input
