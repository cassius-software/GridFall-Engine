#pragma once
// ---------------------------------------------------------------------------
//  Articulated First-Person Weapon Viewmodel Mesh Builder & Mocap-Style
//  Damped-Spring + Analytical 2-Bone IK Animation Rig (clean-room, zero-alloc)
// ---------------------------------------------------------------------------
//  Zero commercial firearm trademarks. Generic original 2039 tactical carbine
//  and sidearm parametric geometry built directly in view-space.
//  Uses gridfall::detmath for cross-platform deterministic trigonometry.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "../core/detmath.hpp"

namespace gridfall::viewmodel {

enum class WeaponModelKind : uint8_t {
    Carbine2039 = 0, // original 2039 modular rifle
    Sidearm2039 = 1, // original 2039 compact pistol
};

struct RigVertex {
    float px, py, pz;
    float nx, ny, nz;
    float r, g, b;
    float mat_id; // 3.0 = anodized metal, 2.0 = matte polymer, 4.0 = optic glass/glow
};

struct PoseInput {
    float move_speed_01  = 0.0f; // 0 idle .. 1 sprint
    float ads_01         = 0.0f; // 0 hip .. 1 cheek-weld ADS
    float venom_01       = 0.0f; // 0 normal .. 1 taut Venom overdrive stance
    float dive_roll_rad  = 0.0f; // momentum dive/slide roll lean
    float reload_01      = 0.0f; // 0 = idle, (0..1) reload phase
    bool  dry_reload     = false;
    bool  fire_pulse     = false;
    float dt_s           = 1.0f / 60.0f;
};

struct PoseOutput {
    float off_x = 0.0f, off_y = 0.0f, off_z = 0.0f;
    float pitch_rad = 0.0f, yaw_rad = 0.0f, roll_rad = 0.0f;
    float bolt_kick_m = 0.0f; // reciprocating slide/bolt blowback
    float mag_drop_m  = 0.0f; // reload magazine translation
};

struct IkJoint2Bone {
    float elbow_x = 0.0f, elbow_y = 0.0f;
    bool  valid   = false;
};

// Analytical planar 2-bone IK solver (law of cosines, safely clamped).
[[nodiscard]] inline IkJoint2Bone solve_2bone_ik(float target_x, float target_y,
                                                 float len_upper, float len_lower) noexcept {
    IkJoint2Bone out{};
    const float d2 = target_x * target_x + target_y * target_y;
    const float max_r = (len_upper + len_lower) * 0.999f;
    const float min_r = std::fabs(len_upper - len_lower) + 1e-4f;
    const float d = std::clamp(std::sqrt(d2), min_r, max_r);
    const float cos_a = std::clamp((len_upper * len_upper + d * d - len_lower * len_lower) /
                                   (2.0f * len_upper * d), -1.0f, 1.0f);
    const float sin_a = std::sqrt(std::max(0.0f, 1.0f - cos_a * cos_a));
    const float ux = target_x / std::max(1e-5f, std::sqrt(d2));
    const float uy = target_y / std::max(1e-5f, std::sqrt(d2));
    // Elbow bent downward/outward relative to target ray
    out.elbow_x = (ux * cos_a + uy * sin_a) * len_upper;
    out.elbow_y = (uy * cos_a - ux * sin_a) * len_upper;
    out.valid = std::isfinite(out.elbow_x) && std::isfinite(out.elbow_y);
    return out;
}

class FpViewmodelRig {
public:
    float phase_s       = 0.0f;
    float recoil_pitch  = 0.0f, recoil_pitch_v = 0.0f;
    float recoil_z      = 0.0f, recoil_z_v     = 0.0f;
    float bolt_kick     = 0.0f, bolt_kick_v    = 0.0f;
    float roll_smooth   = 0.0f;

    PoseOutput step(const PoseInput& in) noexcept {
        const float dt = std::clamp(in.dt_s, 0.0f, 0.05f);
        // Breathing cadence tightens under Venom overdrive
        const float freq = 1.6f + 1.4f * in.move_speed_01 + 1.1f * in.venom_01;
        phase_s += dt * freq;
        if (phase_s > 62.83185f) phase_s -= 62.83185f;

        if (in.fire_pulse) {
            recoil_pitch_v += 3.8f * (1.0f - 0.35f * in.venom_01);
            recoil_z_v     += 1.6f;
            bolt_kick_v    += 4.2f;
        }

        // Semi-implicit Euler damped springs (stable across dt <= 0.05 s)
        auto spring = [&](float& x, float& v, float k, float c) {
            const float a = -k * x - c * v;
            v += a * dt;
            x += v * dt;
        };
        spring(recoil_pitch, recoil_pitch_v, 195.0f, 22.0f);
        spring(recoil_z,     recoil_z_v,     210.0f, 24.0f);
        spring(bolt_kick,    bolt_kick_v,    260.0f, 26.0f);

        const float breath = gridfall::detmath::sin(phase_s) * (1.0f - 0.65f * in.ads_01) * (1.0f - 0.35f * in.venom_01);
        const float bob_x  = gridfall::detmath::cos(phase_s * 0.5f) * 0.012f * in.move_speed_01;
        const float bob_y  = std::fabs(gridfall::detmath::sin(phase_s * 0.5f)) * 0.014f * in.move_speed_01;

        roll_smooth += (in.dive_roll_rad - roll_smooth) * std::min(1.0f, dt * 10.0f);

        // Reload keyframes: drop mag during 0.15..0.55, charge bolt on dry reload 0.70..0.92
        float mag_drop = 0.0f;
        float reload_pitch = 0.0f;
        float extra_bolt = 0.0f;
        if (in.reload_01 > 0.001f && in.reload_01 < 0.999f) {
            const float t = in.reload_01;
            if (t < 0.55f) mag_drop = std::clamp((t - 0.12f) / 0.25f, 0.0f, 1.0f) * 0.18f;
            else           mag_drop = std::clamp(1.0f - (t - 0.55f) / 0.25f, 0.0f, 1.0f) * 0.18f;
            reload_pitch = -0.28f * gridfall::detmath::sin(t * 3.1415926f);
            if (in.dry_reload && t > 0.70f && t < 0.92f) {
                extra_bolt = 0.055f * gridfall::detmath::sin(((t - 0.70f) / 0.22f) * 3.1415926f);
            }
        }

        PoseOutput out{};
        // Hip position -> ADS cheek-weld snap
        out.off_x = (0.17f * (1.0f - in.ads_01)) + bob_x;
        out.off_y = -0.15f + 0.045f * in.ads_01 + breath * 0.0045f - bob_y;
        out.off_z = -0.34f + 0.07f * in.ads_01 + recoil_z * 0.032f;
        out.pitch_rad = recoil_pitch * 0.065f + reload_pitch;
        out.yaw_rad   = -0.02f * (1.0f - in.ads_01);
        out.roll_rad  = roll_smooth + (in.venom_01 * -0.04f);
        out.bolt_kick_m = std::clamp(bolt_kick * 0.022f + extra_bolt, 0.0f, 0.075f);
        out.mag_drop_m  = mag_drop;
        return out;
    }
};

// Appends one CCW outward-facing axis-aligned box into a fixed vertex array.
template <size_t MaxVerts>
inline bool append_rig_box(std::array<RigVertex, MaxVerts>& out,
                           size_t& count,
                           float x0, float y0, float z0,
                           float x1, float y1, float z1,
                           float r, float g, float b, float mat_id) noexcept {
    if (count + 36 > MaxVerts) return false;
    auto quad = [&](float ax, float ay, float az,
                    float bx, float by, float bz,
                    float cx, float cy, float cz,
                    float dx, float dy, float dz,
                    float nx, float ny, float nz) {
        out[count++] = {ax, ay, az, nx, ny, nz, r, g, b, mat_id};
        out[count++] = {bx, by, bz, nx, ny, nz, r, g, b, mat_id};
        out[count++] = {cx, cy, cz, nx, ny, nz, r, g, b, mat_id};
        out[count++] = {ax, ay, az, nx, ny, nz, r, g, b, mat_id};
        out[count++] = {cx, cy, cz, nx, ny, nz, r, g, b, mat_id};
        out[count++] = {dx, dy, dz, nx, ny, nz, r, g, b, mat_id};
    };
    quad(x0, y0, z1, x1, y0, z1, x1, y1, z1, x0, y1, z1,  0,  0,  1);
    quad(x1, y0, z0, x0, y0, z0, x0, y1, z0, x1, y1, z0,  0,  0, -1);
    quad(x1, y0, z1, x1, y0, z0, x1, y1, z0, x1, y1, z1,  1,  0,  0);
    quad(x0, y0, z0, x0, y0, z1, x0, y1, z1, x0, y1, z0, -1,  0,  0);
    quad(x0, y1, z1, x1, y1, z1, x1, y1, z0, x0, y1, z0,  0,  1,  0);
    quad(x0, y0, z0, x1, y0, z0, x1, y0, z1, x0, y0, z1,  0, -1,  0);
    return true;
}

inline constexpr size_t kMaxViewmodelVerts = 512;

// Builds multi-part articulated original 2039 carbine or sidearm in local weapon space (-Z forward).
inline size_t build_weapon_mesh(WeaponModelKind kind,
                                bool suppressed,
                                const PoseOutput& pose,
                                std::array<RigVertex, kMaxViewmodelVerts>& out) noexcept {
    size_t n = 0;
    const float bk = pose.bolt_kick_m;
    const float md = pose.mag_drop_m;

    if (kind == WeaponModelKind::Carbine2039) {
        // Upper & lower receiver
        append_rig_box(out, n, -0.028f, -0.022f, -0.18f,  0.028f,  0.036f,  0.10f, 0.14f, 0.15f, 0.17f, 3.0f);
        // Vented handguard
        append_rig_box(out, n, -0.024f, -0.014f, -0.44f,  0.024f,  0.030f, -0.18f, 0.18f, 0.19f, 0.21f, 2.0f);
        // Barrel
        append_rig_box(out, n, -0.010f,  0.002f, -0.52f,  0.010f,  0.022f, -0.44f, 0.10f, 0.11f, 0.12f, 3.0f);
        // Slotted optic rail
        append_rig_box(out, n, -0.013f,  0.036f, -0.34f,  0.013f,  0.044f,  0.06f, 0.20f, 0.21f, 0.23f, 3.0f);
        // Reflex optic housing + lens
        append_rig_box(out, n, -0.020f,  0.044f, -0.12f,  0.020f,  0.076f, -0.04f, 0.11f, 0.12f, 0.14f, 3.0f);
        append_rig_box(out, n, -0.014f,  0.050f, -0.04f,  0.014f,  0.070f, -0.036f, 0.12f, 0.88f, 0.55f, 4.0f);
        // Reciprocating bolt / charging handle
        append_rig_box(out, n,  0.026f,  0.008f, -0.10f + bk, 0.042f, 0.022f, -0.05f + bk, 0.32f, 0.33f, 0.36f, 3.0f);
        // Magazine + amber witness strip
        append_rig_box(out, n, -0.015f, -0.145f - md, -0.14f, 0.015f, -0.022f - md, -0.07f, 0.13f, 0.14f, 0.15f, 2.0f);
        append_rig_box(out, n,  0.015f, -0.120f - md, -0.12f, 0.017f, -0.050f - md, -0.09f, 0.85f, 0.62f, 0.18f, 4.0f);
        // Pistol grip & trigger guard
        append_rig_box(out, n, -0.016f, -0.115f,  0.00f,  0.016f, -0.022f,  0.05f, 0.12f, 0.12f, 0.13f, 2.0f);
        append_rig_box(out, n, -0.010f, -0.050f, -0.06f,  0.010f, -0.042f,  0.00f, 0.14f, 0.14f, 0.16f, 3.0f);
        if (suppressed) {
            append_rig_box(out, n, -0.019f, -0.007f, -0.68f, 0.019f, 0.031f, -0.52f, 0.12f, 0.12f, 0.14f, 3.0f);
        }
    } else {
        // Original 2039 compact sidearm
        append_rig_box(out, n, -0.016f, -0.012f, -0.16f,  0.016f,  0.026f,  0.06f, 0.15f, 0.16f, 0.18f, 2.0f);
        append_rig_box(out, n, -0.015f,  0.008f, -0.15f + bk, 0.015f, 0.030f, 0.05f + bk, 0.22f, 0.24f, 0.27f, 3.0f);
        append_rig_box(out, n, -0.014f, -0.115f - md, -0.01f, 0.014f, -0.012f - md, 0.05f, 0.12f, 0.12f, 0.14f, 2.0f);
        append_rig_box(out, n, -0.010f,  0.030f, -0.08f,  0.010f,  0.046f, -0.03f, 0.12f, 0.88f, 0.55f, 4.0f);
        if (suppressed) {
            append_rig_box(out, n, -0.015f, 0.002f, -0.31f, 0.015f, 0.030f, -0.16f, 0.12f, 0.13f, 0.15f, 3.0f);
        }
    }
    return n;
}

} // namespace gridfall::viewmodel
