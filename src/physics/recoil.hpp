// ===========================================================================
//  physics/recoil.hpp - deterministic second-order camera recoil (WS-4)
//
//  Every trigger pull drives four damped springs with the round's impulse
//  J = projectile mass x muzzle velocity (N s, from ordnance.cfg):
//
//    pitch   frame-1 snap (the camera is already up on the tick the round
//            leaves) plus a velocity kick, so the muzzle keeps climbing for a
//            few frames and then the spring pulls it home
//    yaw     a small deterministic left/right walk (alternating by shot index,
//            no RNG) so sustained fire draws a recognisable pattern
//    fov     +1.5 deg punch per shot (the "thump" in the viewer)
//    kick_z  viewmodel kickback toward the camera, metres
//
//  Each spring is x'' = -k x - c x' with the vision's stiffness k = 180 and
//  damping c = 22 (zeta ~ 0.82: one small overshoot, settled in ~0.4 s),
//  integrated with semi-implicit Euler on the player's time group, so under
//  Venom the recoil plays out at Kira's own 0.65x pace. Plain float maths,
//  no transcendental calls: bit-identical on every compiler in gate 20.
//
//  The pitch/yaw offsets add to the aim the round is fired along, which is
//  what makes recoil a gameplay system rather than a camera effect: a held
//  trigger climbs, and the shooter has to pull down to stay on target.
// ===========================================================================
#pragma once

#include <cstdint>

#include "core/config.hpp"
#include "core/hash.hpp"
#include "core/simd_branchless.hpp"

namespace gridfall::recoil {

struct Tuning {
    float stiffness = 180.0f;          // k  (1/s^2)
    float damping = 22.0f;             // c  (1/s)
    float snap_rad_per_ns = 0.004f;    // frame-1 pitch snap per N s of impulse
    float climb_rad_per_ns = 0.35f;    // pitch velocity kick (rad/s) per N s
    float yaw_frac = 0.25f;            // yaw walk as a fraction of the pitch snap
    float fov_punch_deg = 1.5f;        // per shot
    float kick_m_per_ns = 0.006f;      // viewmodel kickback (m) per N s
    float max_pitch_rad = 0.35f;
    float max_fov_deg = 6.0f;
    float max_kick_m = 0.15f;

    static Tuning from_config(const core::Config& c) noexcept {
        Tuning t;
        t.stiffness = c.f32("recoil.stiffness", 180.0f);
        t.damping = c.f32("recoil.damping", 22.0f);
        t.snap_rad_per_ns = c.f32("recoil.snap_rad_per_ns", 0.004f);
        t.climb_rad_per_ns = c.f32("recoil.climb_rad_per_ns", 0.35f);
        t.yaw_frac = c.f32("recoil.yaw_frac", 0.25f);
        t.fov_punch_deg = c.f32("recoil.fov_punch_deg", 1.5f);
        t.kick_m_per_ns = c.f32("recoil.kick_m_per_ns", 0.006f);
        t.max_pitch_rad = c.f32("recoil.max_pitch_rad", 0.35f);
        t.max_fov_deg = c.f32("recoil.max_fov_deg", 6.0f);
        t.max_kick_m = c.f32("recoil.max_kick_m", 0.15f);
        return t;
    }
};

struct Spring {
    float x = 0.0f;   // displacement from rest
    float v = 0.0f;   // velocity

    void step(float k, float c, float dt) noexcept {
        const float a = -k * x - c * v;
        v += a * dt;               // semi-implicit (symplectic) Euler: stable for k dt^2 < 4
        x += v * dt;
        // flush denormal tails so a settled spring hashes as exactly zero
        if (x < 1e-7f && x > -1e-7f && v < 1e-6f && v > -1e-6f) { x = 0.0f; v = 0.0f; }
    }
};

struct State {
    Spring   pitch, yaw, fov, kick;
    uint32_t shots = 0;
    float    last_impulse = 0.0f;

    [[nodiscard]] uint64_t hash() const noexcept {
        core::Hasher h;
        h.f32(pitch.x); h.f32(pitch.v); h.f32(yaw.x); h.f32(yaw.v);
        h.f32(fov.x); h.f32(fov.v); h.f32(kick.x); h.f32(kick.v);
        h.u32(shots); h.f32(last_impulse);
        return h.value();
    }
};

// Impulse of one trigger pull (N s). A shotgun's mass is the whole charge.
[[nodiscard]] inline float impulse_ns(float mass_g, float velocity_mps) noexcept {
    return mass_g * 0.001f * velocity_mps;
}

// Applies one shot. Call AFTER the round has been fired along the current
// offset: the first round goes where it was aimed, the camera snaps on the
// same tick, and the next round inherits the climb.
inline void kick(State& s, const Tuning& t, float impulse) noexcept {
    if (impulse <= 0.0f) return;
    const float snap = impulse * t.snap_rad_per_ns;
    s.pitch.x = math::branchless_clamp(s.pitch.x + snap, -t.max_pitch_rad, t.max_pitch_rad);
    s.pitch.v += impulse * t.climb_rad_per_ns;
    const float side = (s.shots & 1u) ? 1.0f : -1.0f;
    s.yaw.x += side * snap * t.yaw_frac;
    s.yaw.v += side * impulse * t.climb_rad_per_ns * t.yaw_frac;
    s.fov.x = math::branchless_clamp(s.fov.x + t.fov_punch_deg, 0.0f, t.max_fov_deg);
    s.kick.x = math::branchless_clamp(s.kick.x + impulse * t.kick_m_per_ns, 0.0f, t.max_kick_m);
    s.last_impulse = impulse;
    ++s.shots;
}

inline void step(State& s, const Tuning& t, float dt) noexcept {
    s.pitch.step(t.stiffness, t.damping, dt);
    s.yaw.step(t.stiffness, t.damping, dt);
    s.fov.step(t.stiffness, t.damping, dt);
    s.kick.step(t.stiffness, t.damping, dt);
    s.pitch.x = math::branchless_clamp(s.pitch.x, -t.max_pitch_rad, t.max_pitch_rad);
}

} // namespace gridfall::recoil
