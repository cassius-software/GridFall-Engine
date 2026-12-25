// ===========================================================================
//  tests/campaign_bot.hpp - a scripted player for the end-to-end campaign
//  tests (WS-5, gate 24).
//
//  The bot plays a mission the way a person would: it only produces
//  CommandFrames (sticks, aim, triggers, Venom, interact) and reads what a
//  player could see (positions, health, the mission sheet). It never calls a
//  test hook, never teleports, never edits state. A mission script is a list
//  of steps (walk to a point, shoot a named wall, kill a named boss, blade a
//  named target, interact, hold a position); on top of the current step the
//  bot always cuts a live radio call, returns fire at close hostiles with a
//  line of sight, pops Venom when hurt, and pulls down against its own recoil.
//
//  Everything is deterministic: same build, same mission, same frames.
// ===========================================================================
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include "sim/simulation.hpp"

namespace campaign {

using gridfall::math::Vec3;
using gridfall::sim::CommandFrame;
using gridfall::sim::Simulation;
namespace ecs = gridfall::ecs;
namespace detmath = gridfall::detmath;

enum class Act : uint8_t { Goto, Interact, Kill, Blade, ShootBox, Hold, Finisher };

struct Step {
    Act         act = Act::Goto;
    float       x = 0.0f, z = 0.0f;    // Goto / Hold position
    float       tol = 0.6f;
    const char* name = nullptr;        // agent (Kill / Blade) or box (ShootBox)
    int         ticks = 0;             // Interact / Hold duration
    uint8_t     crouch = 0, sprint = 0;
    uint8_t     venom = 0;             // inject Scorpion Venom for this step (if the meter allows)
    float       aim_y = 1.0f;          // ShootBox: aim height above the box floor
    float       aim_x = 0.0f, aim_z = 0.0f;   // ShootBox: aim point offset from the box centre
    uint8_t     hand = 255;            // ShootBox / Kill: this hand instead of the bot's gun hand
    uint8_t     direct = 0;            // Goto: a waypoint off a searched path - steer straight at it
    uint8_t     has_y = 0;             // Goto: also be on this floor (stairs double back over themselves)
    float       y = 0.0f;
};

inline Step go(float x, float z, uint8_t crouch = 0, uint8_t sprint = 0, float tol = 0.6f) {
    Step s; s.act = Act::Goto; s.x = x; s.z = z; s.crouch = crouch; s.sprint = sprint; s.tol = tol; return s;
}
// A waypoint of a searched path (tools/levels): on floor y, steered at directly
// (optionally crouched, sprinting, or under Venom for the dash through a crossfire).
inline Step to(float x, float y, float z, float tol = 0.45f, uint8_t crouch = 0, uint8_t sprint = 0,
               uint8_t venom = 0) {
    Step s = go(x, z, crouch, sprint, tol); s.direct = 1; s.has_y = 1; s.y = y; s.venom = venom; return s;
}
inline Step with_hand(Step s, uint8_t hand) { s.hand = hand; return s; }
// The same walk, under Venom: the dash through a crossfire.
inline Step dash(float x, float z, float tol = 0.6f) {
    Step s = go(x, z, 0, 1, tol); s.venom = 1; return s;
}
inline Step interact(int ticks) { Step s; s.act = Act::Interact; s.ticks = ticks; return s; }
inline Step kill(const char* name) { Step s; s.act = Act::Kill; s.name = name; return s; }
inline Step blade(const char* name) { Step s; s.act = Act::Blade; s.name = name; s.crouch = 1; return s; }
// One Venom-dosed blade finisher on a boss (RAPTOR: it shears the plating).
// Done once the plating is off or the target is dead.
inline Step finisher(const char* name) { Step s; s.act = Act::Finisher; s.name = name; s.crouch = 1; return s; }
inline Step shoot_box(const char* name, float aim_y = 1.0f) {
    Step s; s.act = Act::ShootBox; s.name = name; s.aim_y = aim_y; return s;
}
inline Step hold(float x, float z, int ticks, uint8_t crouch = 1) {
    Step s; s.act = Act::Hold; s.x = x; s.z = z; s.ticks = ticks; s.crouch = crouch; return s;
}

class Bot {
public:
    // gun_hand: 0 = right trigger (R2), 1 = left (L2). blade_hand: the hand
    // holding w.cqc_blade, 255 = none.
    Bot(std::vector<Step> steps, uint8_t gun_hand, uint8_t blade_hand = 255)
        : steps_(std::move(steps)), gun_(gun_hand), blade_(blade_hand) {}

    float engage_r = 11.0f;     // return fire at hostiles closer than this
    float venom_hp = 65.0f;     // pop Venom below this much health
    bool  stealthy = false;     // true: never return fire (a ghost run)

    [[nodiscard]] bool finished() const noexcept { return idx_ >= steps_.size(); }
    [[nodiscard]] size_t step_index() const noexcept { return idx_; }

    CommandFrame frame(const Simulation& s) {
        CommandFrame c{};
        const Vec3 p = s.player_pos();
        ++t_;
        bool busy_trigger = false;      // the step itself is aiming and firing
        bool hold_still = false;

        while (idx_ < steps_.size()) {
            Step& st = steps_[idx_];
            bool advance = false;
            if (st.venom && s.venom_meter() > 0.21f) c.venom = 1;
            switch (st.act) {
                case Act::Goto: {
                    const bool floor_ok = !st.has_y || std::fabs(p.y - st.y) < 0.6f;
                    if (dist(p, st.x, st.z) < st.tol && floor_ok) { advance = true; break; }
                    if (st.direct) aim_stick(c, p, st.x, st.z);
                    else steer(s, c, p, st.x, st.z);
                    c.crouch = st.crouch;
                    c.sprint = st.sprint;
                    face(c, p, st.x, st.z);
                    break;
                }
                case Act::Interact:
                    c.interact = 1;
                    hold_still = true;
                    if (++in_step_ >= st.ticks) advance = true;
                    break;
                case Act::Hold:
                    if (dist(p, st.x, st.z) > 0.5f) steer(s, c, p, st.x, st.z);
                    c.crouch = st.crouch;
                    if (++in_step_ >= st.ticks) advance = true;
                    break;
                case Act::ShootBox: {
                    const uint32_t b = s.named_box(st.name);
                    if (b == gridfall::world::kNoBox || !s.box_active(b)) { advance = true; break; }
                    const Vec3 mn = s.geometry().box_min(b), mx = s.geometry().box_max(b);
                    const float tx = (mn.x + mx.x) * 0.5f + st.aim_x, tz = (mn.z + mx.z) * 0.5f + st.aim_z;
                    aim(c, p, tx, mn.y + st.aim_y, tz);
                    pull(c, st.hand != 255 ? st.hand : gun_);
                    busy_trigger = true;
                    hold_still = true;
                    break;
                }
                case Act::Kill: {
                    const ecs::Entity e = s.named_agent(st.name);
                    Vec3 at{};
                    if (!alive(s, e, at)) { advance = true; break; }
                    const Vec3 eye{p.x, p.y + 1.55f, p.z, 0.0f};
                    const Vec3 chest{at.x, at.y + 1.15f, at.z, 0.0f};
                    // PHANTOM under camouflage is a shimmer: no shot until he
                    // shows himself (a strike, a hit) or her Venom senses find him
                    const bool clear = !s.geometry().line_blocked(eye, chest) &&
                                       visible(s, s.world().get<ecs::Health>(e), p, at.x, at.z);
                    const float d = dist(p, at.x, at.z);
                    aim(c, p, at.x, chest.y, at.z);
                    if (clear && d < 14.0f) {
                        pull(c, st.hand != 255 ? st.hand : gun_);
                        busy_trigger = true;
                        if (d > 6.0f) steer(s, c, p, at.x, at.z);   // close to shotgun range
                    } else {
                        steer(s, c, p, at.x, at.z);
                        c.sprint = d > 6.0f ? 1 : 0;
                    }
                    break;
                }
                case Act::Finisher:
                case Act::Blade: {
                    const ecs::Entity e = s.named_agent(st.name);
                    Vec3 at{};
                    if (!alive(s, e, at)) { advance = true; break; }
                    if (st.act == Act::Finisher) {
                        const ecs::Boss* bs = s.boss(e);
                        if (!bs || bs->stripped) { advance = true; break; }
                    }
                    const auto* per = s.world().get<ecs::Perception>(e);
                    float fs = 0.0f, fc = 1.0f;
                    if (per) detmath::sincos(per->facing, fs, fc);
                    const bool alerted = per && per->suspicion >= 0.5f;
                    const float d = dist(p, at.x, at.z);
                    // circle to his back while he is unaware; straight in once he is not
                    const float bx = alerted ? at.x : at.x - fs * 0.9f, bz = alerted ? at.z : at.z - fc * 0.9f;
                    if (d > 1.5f) {
                        steer(s, c, p, bx, bz);
                        c.crouch = alerted ? 0 : st.crouch;
                        c.sprint = alerted ? 1 : 0;
                        face(c, p, at.x, at.z);
                    } else {
                        aim(c, p, at.x, at.y + 1.2f, at.z);
                        // an aware target needs the Venom execution; so does a
                        // finisher on a boss's plating
                        const bool need_venom = alerted || st.act == Act::Finisher;
                        if (need_venom && !s.venom_active() && s.venom_meter() > 0.21f) c.venom = 1;
                        if (!need_venom || s.venom_active()) pull(c, blade_);
                        busy_trigger = true;
                        hold_still = true;
                    }
                    break;
                }
            }
            if (!advance) break;
            ++idx_;
            in_step_ = 0;
        }

        // ---- reflexes -------------------------------------------------------
        if (!busy_trigger && !stealthy) {
            Vec3 radio{};
            Vec3 tgt{};
            if (s.active_radio_call(radio) && dist(p, radio.x, radio.z) < 18.0f) {
                aim(c, p, radio.x, radio.y + 1.15f, radio.z);
                pull(c, gun_);
                if (dist(p, radio.x, radio.z) > 6.0f && !hold_still) {
                    steer(s, c, p, radio.x, radio.z);
                    c.sprint = 1;
                }
            } else if (nearest_hostile(s, p, tgt)) {
                aim(c, p, tgt.x, tgt.y, tgt.z);
                pull(c, gun_);
            }
        }
        if (s.player_health() < venom_hp && s.venom_meter() > 0.21f) c.venom = 1;
        // pull down against the recoil springs: the sim adds its current
        // offset to the aim, so the bot subtracts it to stay on target
        c.aim_pitch -= s.recoil_pitch();
        c.aim_yaw -= s.recoil_yaw();
        return c;
    }

private:
    static float dist(Vec3 p, float x, float z) noexcept {
        return std::sqrt((x - p.x) * (x - p.x) + (z - p.z) * (z - p.z));
    }
    static void face(CommandFrame& c, Vec3 p, float x, float z) noexcept {
        c.aim_yaw = detmath::atan2(x - p.x, z - p.z);
        c.aim_pitch = 0.0f;
    }
    static void aim(CommandFrame& c, Vec3 p, float x, float y, float z) noexcept {
        c.aim_yaw = detmath::atan2(x - p.x, z - p.z);
        const float flat = std::sqrt((x - p.x) * (x - p.x) + (z - p.z) * (z - p.z));
        c.aim_pitch = detmath::atan2(y - (p.y + 1.55f), flat);
    }
    static void pull(CommandFrame& c, uint8_t hand) noexcept {
        if (hand == 0) c.fire = 1;
        else if (hand == 1) c.fire_left = 1;
    }
    // What a player can actually draw a bead on: an optically camouflaged
    // agent only inside Venom-sense range while Venom is running.
    static bool visible(const Simulation& s, const ecs::Health* hp, Vec3 p, float x, float z) {
        if (!hp || !(hp->flags & gridfall::ai::kFlagCamo)) return true;
        return s.venom_active() && dist(p, x, z) < 6.0f;
    }
    static bool alive(const Simulation& s, ecs::Entity e, Vec3& at) {
        if (e == ecs::kNullEntity) return false;
        const auto* hp = s.world().get<ecs::Health>(e);
        const auto* tf = s.world().get<ecs::Transform>(e);
        if (!hp || !tf || hp->current <= 0.0f) return false;
        at = {tf->pos[0], tf->pos[1], tf->pos[2], 0.0f};
        return true;
    }

    static void aim_stick(CommandFrame& c, Vec3 p, float x, float z) noexcept {
        const float d = dist(p, x, z);
        if (d < 1e-3f) return;
        c.move_x = (x - p.x) / d;
        c.move_z = (z - p.z) / d;
    }
    // Walk toward (x, z). If the straight line is blocked at knee height, take
    // the best of eight headings whose 1.5 m probe is clear (the m1 bot's
    // greedy detour), so a script can name the destination, not every corner.
    void steer(const Simulation& s, CommandFrame& c, Vec3 p, float x, float z) const {
        const float d = dist(p, x, z);
        if (d < 1e-3f) return;
        float mx = (x - p.x) / d, mz = (z - p.z) / d;
        const Vec3 a{p.x, p.y + 0.5f, p.z, 0.0f};
        const float probe = d < 1.5f ? d : 1.5f;
        if (s.geometry().line_blocked(a, {p.x + mx * probe, p.y + 0.5f, p.z + mz * probe, 0.0f})) {
            float best = 1.0e30f;
            for (uint32_t k = 0; k < 8; ++k) {
                float sk, ck;
                detmath::sincos(static_cast<float>(k) * 0.785398163f, sk, ck);
                const Vec3 b{p.x + sk * 1.5f, p.y + 0.5f, p.z + ck * 1.5f, 0.0f};
                if (s.geometry().line_blocked(a, b)) continue;
                const float score = dist(b, x, z);
                if (score < best) { best = score; mx = sk; mz = ck; }
            }
        }
        c.move_x = mx;
        c.move_z = mz;
    }

    bool nearest_hostile(const Simulation& s, Vec3 p, Vec3& out) const {
        const auto& tf = s.world().pool<ecs::Transform>();
        float best = engage_r;
        bool found = false;
        const Vec3 eye{p.x, p.y + 1.55f, p.z, 0.0f};
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            if (!s.world().has<ecs::AgentState>(e)) continue;
            const auto* hp = s.world().get<ecs::Health>(e);
            if (!hp || hp->current <= 0.0f || hp->team == 0) continue;
            if (hp->flags & gridfall::ai::kFlagHoldFire) continue;
            if (!visible(s, hp, p, tf.data[i].pos[0], tf.data[i].pos[2])) continue;
            const auto* per = s.world().get<ecs::Perception>(e);
            if (per && per->suspicion < 0.5f) continue;          // leave the unaware alone
            const Vec3 chest{tf.data[i].pos[0], tf.data[i].pos[1] + 1.15f, tf.data[i].pos[2], 0.0f};
            const float d = dist(p, chest.x, chest.z);
            if (d >= best || s.geometry().line_blocked(eye, chest)) continue;
            best = d;
            out = chest;
            found = true;
        }
        return found;
    }

    std::vector<Step> steps_;
    uint8_t gun_ = 0, blade_ = 255;
    size_t idx_ = 0;
    int in_step_ = 0;
    uint64_t t_ = 0;
};

} // namespace campaign
