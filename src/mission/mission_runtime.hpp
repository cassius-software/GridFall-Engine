// ===========================================================================
//  mission/mission_runtime.hpp - declarative objective-graph interpreter
//
//  Loads the `.gmb` bytecode emitted by `gridc mission` (see tools/gridc) and
//  evaluates the objective graph each tick against simulation events. No C++
//  changes are needed to add or restructure a mission (dossier criterion S6).
//
//  DSL -> bytecode contract (GMB1):
//    magic u32 'GMB1' | u16 version | u16 flags | u32 string_count
//    strings: u16 len + bytes | u32 objective_count
//    objective: u16 name_idx, u16 type, u16 req_count, u16 req[], u32 param_a,
//               f32 param_b, u32 param_c
//    u32 branch_count, branch: u8 cond, u8 op, i16 threshold, u16 goto, u16 label
//    u32 reward_intel
// ===========================================================================
#pragma once
#include "../core/save_fields.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <array>

#include "core/simd_branchless.hpp"
#include "core/file_io.hpp"

namespace gridfall::mission {

enum class ObjType : uint8_t {
    ScanTargets = 0, DestroyStructure = 1, ReachVolume = 2,
    InterceptionLock = 3, Eliminate = 4, SurviveTicks = 5,
    // WS-5 campaign objectives
    CollectIntel = 6, EliminateTarget = 7, ExecuteTarget = 8, InteractVolume = 9
};

enum class ObjState : uint8_t { Locked = 0, Active = 1, Done = 2, Failed = 3 };

enum class Cond : uint8_t {
    RadioInterrupted = 0, HeatTier = 1, PlayerDetected = 2, Collateral = 3,
    ObjectiveDone = 4, MissionComplete = 5
};

// A mission volume is authored in YAML and shipped in the .gmb bytecode, so no
// checkpoint/extraction coordinate lives in C++ any more (STATUS.md §2 fix).
struct Volume {
    std::string id;
    uint32_t    name_index = 0;   // string-table index, matches objective param_a
    float       cx = 0.0f, cy = 0.0f, cz = 0.0f;
    float       radius_m = 2.5f;
    float       min_y = -1.0f, max_y = 1.0f;
    // portal_* / roadblock_* / lz_* volumes are spawn markers for the heat
    // escalation director, never gameplay triggers (volume_at skips them).
    bool        marker = false;
    GF_SAVE_FIELDS(id, name_index, cx, cy, cz, radius_m, min_y, max_y, marker)
};

// A 5-Act Save the Cat cutscene milestone (0/20/40/60/80/100 %).
struct CutsceneBeat {
    uint8_t     pct = 0;
    std::string label;
    Cond        cond = Cond::ObjectiveDone;
    uint8_t     op = 0;
    int16_t     threshold = 0;
    bool        fired = false;
    GF_SAVE_FIELDS(pct, label, cond, op, threshold, fired)
};

// ---------------------------------------------------------------------------
//  GMB v3: the mission world (WS-5). Geometry, structure, agents, vehicles,
//  Winters Files pickups, traps and the starting kit are authored in the
//  mission YAML; the simulation builds the sector from this and nothing else.
// ---------------------------------------------------------------------------
struct WorldBox {
    uint32_t name = 0;            // string index
    uint8_t  stairs = 0;          // 1 = a stair run (expanded by the simulation)
    float    mn[3]{}, mx[3]{};
    // stairs: x0, step, rise, z_min, z_max, count
    float    x0 = 0.0f, step = 0.0f, rise = 0.0f, z_min = 0.0f, z_max = 0.0f;
    uint32_t count = 0;
    uint8_t  material = 2, flags = 1;
    uint32_t portal_member = 0xFFFFFFFFu;
    uint8_t  has_member = 0;
    float    member_hp = 0.0f, member_capacity = 1.5f;
    uint16_t member_graph = 0;
    std::vector<uint32_t> supported_by;   // string indices of supporting boxes
    GF_SAVE_FIELDS(name, stairs, mn, mx, x0, step, rise, z_min, z_max, count, material, flags, portal_member, has_member, member_hp, member_capacity, member_graph, supported_by)
};

struct WorldAgent {
    uint32_t name = 0;
    float    x = 0.0f, z = 0.0f;
    uint8_t  role = 0;
    uint16_t squad = 1;
    float    p0x = 0.0f, p0z = 0.0f, p1x = 0.0f, p1z = 0.0f;
    uint8_t  plates = 0;
    float    hp = 100.0f, armor_j = 0.0f;
    uint8_t  team = 1;            // 1 GRID, 2 Delta Squad
    float    probe_y = 8.0f;      // spawn: dropped onto the first surface below this height
};

struct WorldVehicle { uint8_t type = 0; float x = 0.0f, y = 0.0f, z = 0.0f, yaw = 0.0f; };
struct WorldIntel { uint16_t file_id = 0; float x = 0.0f, y = 0.0f, z = 0.0f; };

// lockdown_door: a sealed blast door (box) slams shut; explosive: a rigged
// charge at pos; elite_guards: Winters' detail deploys from a portal volume;
// delta_strike: Dante "Reaper" Riverside + Delta Squad arrive at a portal;
// sheriff_cordon: the Delta Squad Sheriff's arrest closes around Kira (ending).
enum class TrapKind : uint8_t { LockdownDoor = 1, Explosive = 2, EliteGuards = 3, DeltaStrike = 4, SheriffCordon = 5 };
enum class TrapTrigger : uint8_t { Alarm = 1, BossAlert = 2, Volume = 3, Intel = 4, BossDead = 5 };
struct WorldTrap {
    TrapKind    kind = TrapKind::LockdownDoor;
    TrapTrigger trigger = TrapTrigger::Alarm;
    uint32_t    box_name = 0xFFFFu, volume_name = 0xFFFFu, portal_name = 0xFFFFu;
    uint32_t    agent_name = 0xFFFFu;   // boss_alert / boss_dead: this boss only (0xFFFF = any)
    float       x = 0.0f, y = 0.0f, z = 0.0f;
    float       radius_m = 0.0f, joules = 0.0f;
    int32_t     fuse_ticks = 0;
    uint16_t    count = 0;
};

struct MissionWorld {
    bool present = false;
    float bounds[4]{-24.0f, 24.0f, -16.0f, 16.0f};
    float nav_height = 6.0f;
    float spawn[3]{};
    std::vector<uint32_t>     graphs;     // string index per graph id
    std::vector<WorldBox>     boxes;
    std::vector<WorldAgent>   agents;
    std::vector<WorldVehicle> vehicles;
    std::vector<WorldIntel>   intel;
    std::vector<WorldTrap>    traps;
    uint8_t loadout_gated = 0, kit_left = 1, kit_right = 3;
    GF_SAVE_FIELDS(present, bounds, nav_height, spawn, graphs, boxes, agents, vehicles, intel, traps, loadout_gated, kit_left, kit_right)
};

struct Objective {
    std::string name;
    ObjType     type = ObjType::ReachVolume;
    ObjState    state = ObjState::Locked;
    uint32_t    param_a = 0;      // string index (volume / target / graph)
    float       param_b = 0.0f;   // radius, min members, ticks...
    uint32_t    param_c = 0;
    std::vector<uint16_t> requires_ids;
    float       progress = 0.0f;
    uint64_t    activated_tick = 0;   // survive_ticks counts from activation
    GF_SAVE_FIELDS(name, type, state, param_a, param_b, param_c, requires_ids, progress, activated_tick)
};

struct Branch {
    Cond     cond = Cond::RadioInterrupted;
    uint8_t  op = 0;              // 0 >=, 1 <=, 2 ==, 3 >
    int16_t  threshold = 0;
    uint16_t goto_index = 0;
    std::string label;
    bool     fired = false;
    GF_SAVE_FIELDS(cond, op, threshold, goto_index, label, fired)
};

// Sim-side facts the mission graph reads. Written by the simulation each tick;
// the mission graph never inspects ECS internals directly.
struct MissionFacts {
    uint32_t radio_interrupted = 0;
    uint32_t heat_tier = 0;
    uint32_t player_detected = 0;
    uint32_t collateral = 0;
    bool     in_volume = false;
    uint8_t  pad_in_vol_[3]{};
    uint32_t volume_id = 0;
    bool     scanned_all = false;
    uint8_t  pad_scan_[3]{};
    uint32_t scanned = 0;
    uint32_t scanned_required = 0;
    uint32_t members_destroyed = 0;
    uint32_t members_required = 0;
    uint32_t radio_call_ticks_left = 0;
    uint32_t objectives_done = 0;
    bool     mission_complete = false;
    uint8_t  pad_complete_[3]{};
    uint64_t tick = 0;
    // --- WS-5 campaign facts -------------------------------------------------
    uint32_t intel_collected = 0;          // Winters Files picked up this mission
    bool     interact = false;             // interact held this tick
    uint8_t  pad_interact_[3]{};
    struct Named { uint32_t name = 0xFFFFFFFFu; uint32_t value = 0; };
    // destroyed members per structural graph (name = graph string index)
    std::array<Named, 8>  graphs{};
    uint32_t graph_count = 0;
    // named agents: value bit0 dead, bit1 killed by Kira's blade
    std::array<Named, 16> targets{};
    uint32_t target_count = 0;
    bool     per_graph = false;            // v3 missions count members per graph
    uint8_t  pad_end_[3]{};

    [[nodiscard]] uint32_t graph_destroyed(uint32_t name) const noexcept {
        for (uint32_t i = 0; i < graph_count; ++i) if (graphs[i].name == name) return graphs[i].value;
        return 0;
    }
    [[nodiscard]] uint32_t target_state(uint32_t name) const noexcept {
        for (uint32_t i = 0; i < target_count; ++i) if (targets[i].name == name) return targets[i].value;
        return 0;
    }
};

class MissionRuntime {
public:
    // little-endian bounded reader over the bytecode
    struct Reader {
        const uint8_t* data;
        size_t size;
        size_t pos;
        [[nodiscard]] bool ok() const noexcept { return pos <= size; }
        uint8_t u8() { if (pos + 1 > size) { pos = size + 1; return 0; } return data[pos++]; }
        uint16_t u16() { uint16_t v = 0; for (int i = 0; i < 2; ++i) v |= static_cast<uint16_t>(u8()) << (8 * i); return v; }
        uint32_t u32() { uint32_t v = 0; for (int i = 0; i < 4; ++i) v |= static_cast<uint32_t>(u8()) << (8 * i); return v; }
        float f32() { const uint32_t u = u32(); float f; std::memcpy(&f, &u, 4); return f; }
    };
    // LLP64-safe: no `long`/ftell (32-bit on Windows); chunked read, size_t
    // accounting, 1 MiB cap (core/file_io.hpp).
    static constexpr std::size_t kMaxBytecodeBytes = std::size_t{1} << 20;
    bool load(const char* path) {
        std::vector<uint8_t> buf;
        if (core::read_file_bytes(path, buf, kMaxBytecodeBytes) != core::ReadStatus::Ok) return false;
        return load_from_memory(buf.data(), buf.size());
    }

    bool load_from_memory(const uint8_t* data, size_t size) {
        Reader r{data, size, 0};
        if (size < 8 || std::memcmp(data, "GMB1", 4) != 0) return false;
        r.pos = 4;
        const uint16_t version = r.u16();
        r.u16();  // flags
        if (version < 1 || version > 3) return false;   // v2 adds volumes + beats, v3 the world

        const uint32_t str_count = r.u32();
        strings_.clear();
        for (uint32_t i = 0; i < str_count && r.ok(); ++i) {
            const uint16_t len = r.u16();
            if (r.pos + len > r.size) return false;
            strings_.emplace_back(reinterpret_cast<const char*>(r.data + r.pos), len);
            r.pos += len;
        }
        const uint32_t obj_count = r.u32();
        objectives_.clear();
        for (uint32_t i = 0; i < obj_count && r.ok(); ++i) {
            Objective o;
            const uint16_t name_idx = r.u16();
            o.type = static_cast<ObjType>(r.u16());
            const uint16_t req_count = r.u16();
            for (uint16_t k = 0; k < req_count && r.ok(); ++k) o.requires_ids.push_back(r.u16());
            o.param_a = r.u32();
            o.param_b = r.f32();
            o.param_c = r.u32();
            o.name = str(name_idx);
            objectives_.push_back(o);
        }
        const uint32_t br_count = r.u32();
        branches_.clear();
        for (uint32_t i = 0; i < br_count && r.ok(); ++i) {
            Branch b;
            b.cond = static_cast<Cond>(r.u8());
            b.op = r.u8();
            b.threshold = static_cast<int16_t>(r.u16());
            b.goto_index = r.u16();
            b.label = str(r.u16());
            branches_.push_back(b);
        }
        // ---- v2: mission volumes + Save-the-Cat beats (v1 files still load) --
        volumes_.clear();
        beats_.clear();
        if (version >= 2) {
            const uint32_t vol_count = r.u32();
            for (uint32_t i = 0; i < vol_count && r.ok(); ++i) {
                Volume v;
                v.name_index = r.u16();
                v.cx = r.f32(); v.cy = r.f32(); v.cz = r.f32();
                v.radius_m = r.f32();
                v.min_y = r.f32();
                v.max_y = r.f32();
                v.id = str(v.name_index);
                v.marker = v.id.rfind("portal_", 0) == 0 || v.id.rfind("roadblock_", 0) == 0 ||
                           v.id.rfind("lz_", 0) == 0;
                volumes_.push_back(v);
            }
            const uint32_t beat_count = r.u32();
            for (uint32_t i = 0; i < beat_count && r.ok(); ++i) {
                CutsceneBeat b;
                b.pct = r.u8();
                const uint16_t label_idx = r.u16();
                b.cond = static_cast<Cond>(r.u8());
                b.op = r.u8();
                b.threshold = static_cast<int16_t>(r.u16());
                b.label = str(label_idx);
                beats_.push_back(b);
            }
        }
        world_ = MissionWorld{};
        if (version >= 3 && !read_world(r)) return false;
        reward_intel_ = r.u32();
        if (!r.ok()) return false;
        loaded_ = true;
        init_states();
        return true;
    }

    bool read_world(Reader& r) {
        MissionWorld& w = world_;
        w.present = true;
        for (float& b : w.bounds) b = r.f32();
        w.nav_height = r.f32();
        for (float& v : w.spawn) v = r.f32();
        const uint32_t gc = r.u32();
        for (uint32_t i = 0; i < gc && r.ok() && i < 64; ++i) w.graphs.push_back(r.u16());
        const uint32_t bc = r.u32();
        for (uint32_t i = 0; i < bc && r.ok() && i < 4096; ++i) {
            WorldBox b;
            b.stairs = r.u8();
            b.name = r.u16();
            if (b.stairs) {
                b.x0 = r.f32(); b.step = r.f32(); b.rise = r.f32(); b.z_min = r.f32(); b.z_max = r.f32();
                b.count = r.u32();
                b.material = r.u8();
                b.flags = r.u8();
            } else {
                for (float& v : b.mn) v = r.f32();
                for (float& v : b.mx) v = r.f32();
                b.material = r.u8();
                b.flags = r.u8();
                b.portal_member = r.u32();
                b.has_member = r.u8();
                if (b.has_member) {
                    b.member_hp = r.f32();
                    b.member_graph = r.u16();
                    b.member_capacity = r.f32();
                    const uint8_t sc = r.u8();
                    for (uint8_t k = 0; k < sc && r.ok(); ++k) b.supported_by.push_back(r.u16());
                }
            }
            w.boxes.push_back(b);
        }
        const uint32_t ac = r.u32();
        for (uint32_t i = 0; i < ac && r.ok() && i < 256; ++i) {
            WorldAgent a;
            std::memset(static_cast<void*>(&a), 0, sizeof a);   // padding too: saves write it raw
            a.name = r.u16();
            a.x = r.f32(); a.z = r.f32();
            a.role = r.u8();
            a.squad = r.u16();
            a.p0x = r.f32(); a.p0z = r.f32(); a.p1x = r.f32(); a.p1z = r.f32();
            a.plates = r.u8();
            a.hp = r.f32();
            a.armor_j = r.f32();
            a.team = r.u8();
            a.probe_y = r.f32();
            w.agents.push_back(a);
        }
        const uint32_t vc = r.u32();
        for (uint32_t i = 0; i < vc && r.ok() && i < 64; ++i) {
            WorldVehicle v;
            std::memset(static_cast<void*>(&v), 0, sizeof v);
            v.type = r.u8();
            v.x = r.f32(); v.y = r.f32(); v.z = r.f32();
            v.yaw = r.f32();
            w.vehicles.push_back(v);
        }
        const uint32_t ic = r.u32();
        for (uint32_t i = 0; i < ic && r.ok() && i < 12; ++i) {
            WorldIntel it;
            it.file_id = r.u16();
            it.x = r.f32(); it.y = r.f32(); it.z = r.f32();
            w.intel.push_back(it);
        }
        const uint32_t tc = r.u32();
        for (uint32_t i = 0; i < tc && r.ok() && i < 64; ++i) {
            WorldTrap t;
            std::memset(static_cast<void*>(&t), 0, sizeof t);
            t.kind = static_cast<TrapKind>(r.u8());
            t.trigger = static_cast<TrapTrigger>(r.u8());
            t.box_name = r.u16(); t.volume_name = r.u16(); t.portal_name = r.u16(); t.agent_name = r.u16();
            t.x = r.f32(); t.y = r.f32(); t.z = r.f32();
            t.radius_m = r.f32(); t.joules = r.f32();
            t.fuse_ticks = static_cast<int32_t>(r.u32());
            t.count = r.u16();
            w.traps.push_back(t);
        }
        w.loadout_gated = r.u8();
        w.kit_left = r.u8();
        w.kit_right = r.u8();
        return r.ok();
    }

    // Activates every objective whose requirements are satisfied.
    void init_states() {
        for (auto& o : objectives_) {
            o.state = o.requires_ids.empty() ? ObjState::Active : ObjState::Locked;
            o.progress = 0.0f;
            o.activated_tick = 0;
        }
        for (auto& b : branches_) b.fired = false;
        completed_ = false;
        tick_entered_.fill(0);
        for (auto& t : tick_entered_) t = 0;
        untimed_ = true;
    }

    // Called once per simulation tick. Returns the list of objectives completed
    // this tick (empty most ticks).
    std::vector<uint32_t> tick(const MissionFacts& facts) {
        std::vector<uint32_t> completed_now;
        if (!loaded_ || completed_) return completed_now;

        // 1. progress evaluation
        for (uint32_t i = 0; i < objectives_.size(); ++i) {
            Objective& o = objectives_[i];
            if (o.state != ObjState::Active) continue;
            bool done = false;
            switch (o.type) {
                case ObjType::ScanTargets:
                    o.progress = static_cast<float>(facts.scanned);
                    done = facts.per_graph ? facts.scanned >= static_cast<uint32_t>(o.param_b) : facts.scanned_all;
                    break;
                case ObjType::DestroyStructure: {
                    // v3 missions name the graph; v1/v2 counted every member
                    const uint32_t n = facts.per_graph ? facts.graph_destroyed(o.param_a) : facts.members_destroyed;
                    o.progress = static_cast<float>(n);
                    done = n >= static_cast<uint32_t>(o.param_b);
                    break;
                }
                case ObjType::ReachVolume:
                case ObjType::InteractVolume: {
                    const bool heat_ok = o.param_c == 0 || facts.heat_tier + 1u <= o.param_c;
                    done = facts.in_volume && (facts.volume_id == o.param_a) && heat_ok &&
                           (o.type == ObjType::ReachVolume || facts.interact);
                    if (done) o.progress = 1.0f;
                    break;
                }
                case ObjType::CollectIntel:
                    o.progress = static_cast<float>(facts.intel_collected);
                    done = facts.intel_collected >= static_cast<uint32_t>(o.param_b);
                    break;
                case ObjType::EliminateTarget:
                    done = (facts.target_state(o.param_a) & 1u) != 0;
                    o.progress = done ? 1.0f : 0.0f;
                    break;
                case ObjType::ExecuteTarget:
                    done = (facts.target_state(o.param_a) & 3u) == 3u;
                    o.progress = done ? 1.0f : 0.0f;
                    break;
                case ObjType::InterceptionLock:
                    // succeeds when the player interrupts an in-progress radio call
                    done = facts.radio_interrupted > 0;
                    o.progress = done ? 1.0f : 0.0f;
                    break;
                case ObjType::SurviveTicks: {
                    // counted from the tick the objective became active
                    const uint64_t held = facts.tick - o.activated_tick;
                    o.progress = static_cast<float>(held);
                    done = held >= static_cast<uint64_t>(o.param_b);
                    break;
                }
                case ObjType::Eliminate:
                    done = facts.collateral >= static_cast<uint32_t>(o.param_b);
                    break;
            }
            if (done) {
                o.state = ObjState::Done;
                completed_now.push_back(i);
            }
        }

        // 2. unlock
        for (auto& o : objectives_) {
            if (o.state != ObjState::Locked) continue;
            bool ready = true;
            for (uint16_t req : o.requires_ids) {
                if (req >= objectives_.size() || objectives_[req].state != ObjState::Done) { ready = false; break; }
            }
            if (ready) { o.state = ObjState::Active; o.activated_tick = facts.tick; }
        }

        // 3. branches (declarative shortcuts, e.g. silent extraction)
        for (auto& b : branches_) {
            if (b.fired) continue;
            uint32_t lhs = 0;
            switch (b.cond) {
                case Cond::RadioInterrupted: lhs = facts.radio_interrupted; break;
                case Cond::HeatTier:         lhs = facts.heat_tier; break;
                case Cond::PlayerDetected:   lhs = facts.player_detected; break;
                case Cond::Collateral:       lhs = facts.collateral; break;
                case Cond::MissionComplete:  lhs = facts.mission_complete; break;
                case Cond::ObjectiveDone:
                    lhs = 0;
                    for (const auto& o : objectives_) if (o.state == ObjState::Done) ++lhs;
                    break;
            }
            const int32_t rhs = b.threshold;
            bool take = false;
            switch (b.op) {
                case 0: take = static_cast<int32_t>(lhs) >= rhs; break;
                case 1: take = static_cast<int32_t>(lhs) <= rhs; break;
                case 2: take = static_cast<int32_t>(lhs) == rhs; break;
                default: take = static_cast<int32_t>(lhs) > rhs; break;
            }
            if (!take) continue;
            b.fired = true;
            if (b.goto_index < objectives_.size()) {
                Objective& target = objectives_[b.goto_index];
                if (target.state == ObjState::Locked) {
                    // A fired branch bypasses the requirement chain for the target
                    // ONLY; prerequisites stay untouched so the log remains honest.
                    target.state = ObjState::Active;
                    target.activated_tick = facts.tick;
                }
            }
        }

        // 4. completion: all objectives done
        bool all_done = true;
        for (const auto& o : objectives_) {
            if (o.state != ObjState::Done) { all_done = false; break; }
        }
        completed_ = all_done;
        return completed_now;
    }

    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] bool completed() const noexcept { return completed_; }
    [[nodiscard]] uint32_t reward_intel() const noexcept { return reward_intel_; }
    [[nodiscard]] const std::vector<Objective>& objectives() const noexcept { return objectives_; }
    [[nodiscard]] const std::vector<Branch>& branches() const noexcept { return branches_; }
    [[nodiscard]] const std::vector<Volume>& volumes() const noexcept { return volumes_; }
    [[nodiscard]] const std::vector<CutsceneBeat>& beats() const noexcept { return beats_; }
    [[nodiscard]] const MissionWorld& world() const noexcept { return world_; }
    [[nodiscard]] const std::string& name() const noexcept { return str(0); }

    // String-table index for a volume name (0xFFFFFFFF if unknown).
    [[nodiscard]] uint32_t volume_index(const char* name) const noexcept { return index_of(name); }

    // Index of the beat that is currently active (highest pct whose condition
    // holds), or 0xFFFFFFFF when none is.
    [[nodiscard]] uint32_t active_beat(const MissionFacts& facts) const noexcept {
        uint32_t active = 0xFFFFFFFFu;
        for (uint32_t i = 0; i < beats_.size(); ++i) {
            const CutsceneBeat& b = beats_[i];
            const int32_t lhs = static_cast<int32_t>(cond_value(b.cond, facts));
            bool take = false;
            switch (b.op) {
                case 0: take = lhs >= b.threshold; break;
                case 1: take = lhs <= b.threshold; break;
                case 2: take = lhs == b.threshold; break;
                default: take = lhs > b.threshold; break;
            }
            if (take) active = i;
        }
        return active;
    }

    [[nodiscard]] static uint32_t cond_value(Cond c, const MissionFacts& facts) noexcept {
        switch (c) {
            case Cond::RadioInterrupted: return facts.radio_interrupted;
            case Cond::HeatTier:         return facts.heat_tier;
            case Cond::PlayerDetected:   return facts.player_detected;
            case Cond::Collateral:       return facts.collateral;
            case Cond::ObjectiveDone:    return facts.objectives_done;
            case Cond::MissionComplete:  return facts.mission_complete ? 1u : 0u;
        }
        return 0;
    }

    // Point-in-volume test against the authored volumes. Neighbouring volumes are
    // allowed to overlap (a stairwell landing legitimately sits inside the deck
    // it serves), so the *closest* centre wins - deterministic and order-free.
    [[nodiscard]] uint32_t volume_at(float x, float y, float z) const noexcept {
        uint32_t best = 0xFFFFFFFFu;
        float best_d2 = 1.0e30f;
        for (const Volume& v : volumes_) {
            if (v.marker) continue;
            if (y < v.min_y || y > v.max_y) continue;
            const float dx = x - v.cx, dz = z - v.cz;
            const float d2 = dx * dx + dz * dz;
            if (d2 <= v.radius_m * v.radius_m && d2 < best_d2) {
                best_d2 = d2;
                best = v.name_index;
            }
        }
        return best;
    }
    [[nodiscard]] const std::string& str(uint32_t i) const noexcept {
        static const std::string kEmpty;
        return i < strings_.size() ? strings_[i] : kEmpty;
    }
    // Resolves a volume/target name to the string index used in objective params.
    [[nodiscard]] uint32_t index_of(const char* name) const noexcept {
        for (uint32_t i = 0; i < strings_.size(); ++i) {
            if (strings_[i] == name) return i;
        }
        return 0xFFFFFFFFu;
    }

    [[nodiscard]] uint32_t active_count() const noexcept {
        uint32_t n = 0;
        for (const auto& o : objectives_) n += (o.state == ObjState::Active) ? 1u : 0u;
        return n;
    }
    [[nodiscard]] uint32_t done_count() const noexcept {
        uint32_t n = 0;
        for (const auto& o : objectives_) n += (o.state == ObjState::Done) ? 1u : 0u;
        return n;
    }

    void print(FILE* out) const {
        std::fprintf(out, "Mission: %s  completed=%d  active=%u done=%u\n",
                     strings_.empty() ? "?" : strings_[0].c_str(), static_cast<int>(completed_),
                     active_count(), done_count());
        for (const auto& o : objectives_) {
            const char* st = o.state == ObjState::Done ? "DONE"
                           : o.state == ObjState::Active ? "ACTIVE"
                           : o.state == ObjState::Locked ? "locked" : "FAILED";
            std::fprintf(out, "  %-20s %-8s progress=%.2f\n", o.name.c_str(), st, static_cast<double>(o.progress));
        }
        for (const auto& b : branches_) {
            std::fprintf(out, "  branch %-18s fired=%d -> %s\n", b.label.c_str(), static_cast<int>(b.fired),
                         b.goto_index < objectives_.size() ? objectives_[b.goto_index].name.c_str() : "?");
        }
        for (const auto& v : volumes_) {
            std::fprintf(out, "  volume %-16s centre=(%.1f, %.1f, %.1f) r=%.1f y=[%.1f, %.1f]\n",
                         v.id.c_str(), static_cast<double>(v.cx), static_cast<double>(v.cy),
                         static_cast<double>(v.cz), static_cast<double>(v.radius_m),
                         static_cast<double>(v.min_y), static_cast<double>(v.max_y));
        }
        for (const auto& b : beats_) {
            std::fprintf(out, "  beat %3u%% %s%s\n", b.pct, b.label.c_str(), b.fired ? "  [FIRED]" : "");
        }
    }

private:

    std::vector<std::string> strings_;
    std::vector<Objective>   objectives_;
    std::vector<Branch>      branches_;
    std::vector<Volume>      volumes_;
    std::vector<CutsceneBeat> beats_;
    MissionWorld             world_;
    std::array<uint64_t, 16> tick_entered_{};
    uint32_t reward_intel_ = 0;
    bool loaded_ = false;
    bool completed_ = false;
    bool untimed_ = true;
    GF_SAVE_FIELDS(strings_, objectives_, branches_, volumes_, beats_, world_, tick_entered_, reward_intel_, loaded_, completed_, untimed_)
};

} // namespace gridfall::mission
