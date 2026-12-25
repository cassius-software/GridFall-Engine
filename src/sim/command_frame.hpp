// ===========================================================================
//  sim/command_frame.hpp - one tick of player intent.
//
//  A CommandFrame is the ONLY way input enters the simulation. It is POD, has
//  no timestamps from the wall clock, and is what the replay log stores and what
//  the loopback transport ships between peers (dossier 7.5 / 7.13).
// ===========================================================================
#pragma once

#include <cstdint>

namespace gridfall::sim {

struct CommandFrame {
    float   move_x = 0.0f;      // -1..1 strafe
    float   move_z = 0.0f;      // -1..1 forward
    float   aim_yaw = 0.0f;     // radians, 0 = +Z
    float   aim_pitch = 0.0f;
    uint8_t sprint = 0;
    uint8_t crouch = 0;
    uint8_t venom = 0;
    uint8_t fire = 0;          // R2 - right-hand weapon (or vehicle cannon)
    uint8_t fire_left = 0;     // L2 - left-hand weapon
    uint8_t swap = 0;          // swap the two hands (asymmetric dual-wield)
    uint8_t mount = 0;         // enter/exit the nearest vehicle (4.0 m)
    uint8_t interact = 0;

    // Untrusted input (network peers, replay files, devices) is clamped before
    // the simulation sees it: non-finite floats become 0, sticks stay in
    // [-1, 1], pitch in +-1.55 rad. Yaw is wrapped by the consumer with
    // detmath::wrap_pi, so no angle far outside [-pi, pi) reaches sin/cos.
    [[nodiscard]] CommandFrame sanitized() const noexcept {
        auto fin = [](float v) { return (v == v && v - v == 0.0f) ? v : 0.0f; };   // NaN/inf -> 0
        auto clampf = [](float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); };
        CommandFrame c = *this;
        c.move_x = clampf(fin(move_x), -1.0f, 1.0f);
        c.move_z = clampf(fin(move_z), -1.0f, 1.0f);
        c.aim_yaw = fin(aim_yaw);
        c.aim_pitch = clampf(fin(aim_pitch), -1.55f, 1.55f);
        return c;
    }

    [[nodiscard]] bool operator==(const CommandFrame& o) const noexcept {
        return move_x == o.move_x && move_z == o.move_z && aim_yaw == o.aim_yaw && aim_pitch == o.aim_pitch &&
               sprint == o.sprint && crouch == o.crouch && venom == o.venom && fire == o.fire &&
               fire_left == o.fire_left && swap == o.swap && mount == o.mount && interact == o.interact;
    }
};

} // namespace gridfall::sim
