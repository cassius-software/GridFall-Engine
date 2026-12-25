// ===========================================================================
//  destruction/structural_graph.hpp - load-bearing member graph
//
//  Destruction must be a gameplay system, not rubble (dossier 6.7): a member
//  that fails redistributes load, overloaded neighbours crack and fail 1-3 s
//  later (giving the player an escape window), and every failure emits the
//  events that re-open navigation, sightlines, sound portals and light probes
//  in the SAME TICK.
// ===========================================================================
#pragma once

#include <cstdint>
#include <array>
#include <cmath>

#include "world/geometry_world.hpp"

namespace gridfall::destruction {

using math::Vec3;

inline constexpr uint32_t kMaxMembers  = 512;
inline constexpr uint32_t kMaxSupports = 4;

enum class MemberState : uint8_t { Intact = 0, Cracking = 1, Destroyed = 2 };

enum class EventKind : uint8_t {
    MemberCracking = 0,        // stress > 1: audible + visual warning, then fails
    MemberDestroyed = 1,
    NavmeshInvalidate = 2,     // nav system rebuilds affected tiles this tick
    OcclusionInvalidate = 3,   // sightline table / Hi-Z dirty
    LightProbeInvalidate = 4,  // local GI probe re-bake
    AcousticPortalOpen = 5,    // sound propagation + AI hearing portal opens
    CoverCreated = 6,          // rubble becomes tactical cover
    EvidenceCreated = 7,       // the Grid remembers: shell casings, debris, bodies
    CollapseComplete = 8
};

struct DestructEvent {
    EventKind kind = EventKind::MemberDestroyed;
    uint32_t  member = 0;
    uint32_t  box = 0;
    Vec3      pos{};
    float     magnitude = 0.0f;
};

struct Member {
    uint32_t    id = 0;                 // member index
    uint32_t    box = world::kNoBox;    // collision box that represents it
    uint8_t     material = 0;
    float       hp = 1.0f;
    float       max_hp = 1.0f;
    float       capacity = 1.0f;        // load it can carry while intact
    float       load = 1.0f;            // current transferred load
    MemberState state = MemberState::Intact;
    int32_t     crack_ticks = 0;        // ticks until failure once cracking
    uint32_t    support_count = 0;
    uint32_t    supports[kMaxSupports] = {};
    uint32_t    graph_id = 0;           // which structure (arcade_support_graph, ...)
};

class StructuralGraph {
public:
    // hp = joules to destroy; capacity = dimensionless load it can carry.
    uint32_t add_member(const world::GeometryWorld& w, uint32_t box, float hp, uint32_t graph_id,
                        float capacity = 1.5f) {
        if (count_ >= kMaxMembers) return world::kNoBox;
        Member m{};
        m.id = count_;
        m.box = box;
        m.material = static_cast<uint8_t>(w.material(box));
        m.hp = hp;
        m.max_hp = hp;
        m.capacity = capacity;         // dimensionless; load is transferred in these units
        m.graph_id = graph_id;
        members_[count_] = m;
        return count_++;
    }

    // Declares that member `child` is supported by `parent` (parent carries child's load).
    bool link(uint32_t child, uint32_t parent) {
        if (child >= count_ || parent >= count_ || child == parent) return false;
        Member& c = members_[child];
        if (c.support_count >= kMaxSupports) return false;
        c.supports[c.support_count++] = parent;
        return true;
    }

    // Applies energy to a member. Returns true if the member died from this hit.
    bool apply_energy(world::GeometryWorld& w, uint32_t member_id, float joules,
                      std::vector<DestructEvent>& out) {
        if (member_id >= count_) return false;
        Member& m = members_[member_id];
        if (m.state == MemberState::Destroyed) return false;
        m.hp -= joules;
        if (m.hp > 0.0f) return false;
        return destroy(w, member_id, out, /*cascade=*/true);
    }

    // Advances cracking members and cascades load. Called once per simulation tick.
    void tick(world::GeometryWorld& w, std::vector<DestructEvent>& out) {
        bool changed = true;
        int guard = 0;
        while (changed && guard++ < 4) {          // max 4 redistribution hops
            changed = false;
            for (uint32_t i = 0; i < count_; ++i) {
                Member& m = members_[i];
                if (m.state != MemberState::Cracking) continue;
                if (--m.crack_ticks <= 0) {
                    destroy(w, i, out, true);
                    changed = true;
                }
            }
        }
    }

    [[nodiscard]] uint32_t count() const noexcept { return count_; }
    [[nodiscard]] const Member& member(uint32_t i) const noexcept { return members_[i]; }
    [[nodiscard]] Member& member(uint32_t i) noexcept { return members_[i]; }
    [[nodiscard]] uint32_t destroyed_count() const noexcept {
        uint32_t n = 0;
        for (uint32_t i = 0; i < count_; ++i) n += (members_[i].state == MemberState::Destroyed) ? 1u : 0u;
        return n;
    }
    [[nodiscard]] uint32_t destroyed_in_graph(uint32_t graph_id) const noexcept {
        uint32_t n = 0;
        for (uint32_t i = 0; i < count_; ++i) {
            if (members_[i].graph_id == graph_id && members_[i].state == MemberState::Destroyed) ++n;
        }
        return n;
    }
    [[nodiscard]] uint32_t member_for_box(uint32_t box) const noexcept {
        for (uint32_t i = 0; i < count_; ++i) {
            if (members_[i].box == box) return i;
        }
        return world::kNoBox;
    }

    [[nodiscard]] uint64_t state_hash() const noexcept {
        core::Hasher h;
        h.u32(count_);
        for (uint32_t i = 0; i < count_; ++i) {
            const Member& m = members_[i];
            h.u32(m.box);
            h.f32(m.hp);
            h.f32(m.load);
            h.u32(static_cast<uint32_t>(m.state));
            h.i32(m.crack_ticks);
        }
        return h.value();
    }

private:
    bool destroy(world::GeometryWorld& w, uint32_t id, std::vector<DestructEvent>& out, bool cascade) {
        Member& m = members_[id];
        if (m.state == MemberState::Destroyed) return false;
        m.state = MemberState::Destroyed;
        m.hp = 0.0f;
        w.set_active(m.box, false);

        const Vec3 mn = w.box_min(m.box);
        const Vec3 mx = w.box_max(m.box);
        const Vec3 centre{(mn.x + mx.x) * 0.5f, (mn.y + mx.y) * 0.5f, (mn.z + mx.z) * 0.5f, 0.0f};

        // Every consequence of structural failure, emitted in the same tick.
        out.push_back({EventKind::MemberDestroyed, id, m.box, centre, m.load});
        out.push_back({EventKind::NavmeshInvalidate, id, m.box, centre, 0.0f});
        out.push_back({EventKind::OcclusionInvalidate, id, m.box, centre, 0.0f});
        out.push_back({EventKind::LightProbeInvalidate, id, m.box, centre, 0.0f});
        out.push_back({EventKind::AcousticPortalOpen, id, m.box, centre, 0.0f});
        out.push_back({EventKind::CoverCreated, id, m.box, centre, 1.0f});
        out.push_back({EventKind::EvidenceCreated, id, m.box, centre, 1.0f});

        // ---- load redistribution -------------------------------------------
        // Load flows child -> support. Losing a SUPPORT therefore overloads the
        // members it was carrying; they crack (with a warning window) and fail a
        // few seconds later. This is what turns one charge into a collapse.
        if (cascade) {
            uint32_t dependants = 0;
            for (uint32_t i = 0; i < count_; ++i) {
                if (i == id) continue;
                const Member& other = members_[i];
                if (other.state == MemberState::Destroyed) continue;
                bool supported_by_me = false;
                uint32_t live_supports = 0;
                for (uint32_t s = 0; s < other.support_count; ++s) {
                    if (other.supports[s] == id) supported_by_me = true;
                    if (other.supports[s] < count_ &&
                        members_[other.supports[s]].state != MemberState::Destroyed) ++live_supports;
                }
                if (!supported_by_me) continue;
                ++dependants;
                Member& child = members_[i];
                // All load shifts to the remaining supports; with none left the
                // member is unsupported, which overloads it immediately.
                const float share = live_supports > 0 ? 1.0f / static_cast<float>(live_supports) : 2.5f;
                child.load += child.load * share + 0.25f;
                if (child.load > child.capacity && child.state == MemberState::Intact) {
                    child.state = MemberState::Cracking;
                    // 1-3 s warning window, deterministic per (member, cause).
                    child.crack_ticks = 60 + static_cast<int32_t>((id * 37u + child.id * 11u) % 121u);
                    out.push_back({EventKind::MemberCracking, child.id, child.box, centre, child.load});
                }
            }
            if (dependants == 0) {
                out.push_back({EventKind::CollapseComplete, id, m.box, centre, 1.0f});
            }
        }
        return true;
    }

    std::array<Member, kMaxMembers> members_{};
    uint32_t count_ = 0;
};

} // namespace gridfall::destruction
