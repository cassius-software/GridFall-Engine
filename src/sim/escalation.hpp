// ===========================================================================
//  sim/escalation.hpp - heat escalation waves, the sector threat matrix and
//  the EXTRADITED / CUSTODY LOCK consequence (WS-3)
//
//  Julian's decision (2026-11-02): keep the beta's six tiers and thresholds
//  (12 / 28 / 44 / 60 / 76 / 92) and fill them with the Project Scorpion
//  vision's units:
//
//    T1 LOCAL SECURITY   nearest patrol re-tasked to the stimulus + a 2-man
//                        light patrol from a sector entry portal
//    T2 TACTICAL QRF     interceptor rushes a 4-man breach team in; SMGs and
//                        flashbangs
//    T3 HEAVY STRIKE     armored SUVs park across the escape lanes; riflemen
//                        in ballistic vests (armor 100) hold behind them
//    T4 RECON ROTOR      rotorcraft orbits the last known position; its
//                        searchlight floods Kira for every guard, and a sniper
//                        fires a physical 7.62 round after 120 lit ticks
//    T5 PMC SIEGE        APC with a roof 20 mm autocannon (physical HE rounds
//                        that chew through cover); thermal hunters drop smoke
//                        and breach destructible walls to flank
//    T6 BLACK-SITE       gunship inserts a 6-strong Venom kill-squad (0.45x
//                        during Kira's Venom) and calls a creeping bombardment
//                        that levels the cover she is hiding behind
//
//  Everything here is plain data + pure functions over it. The simulation owns
//  the instances, hashes them, and does the spawning (it owns the ECS).
//  Deterministic: integer tick counters, detmath angles, no RNG, no wall clock.
// ===========================================================================
#pragma once
#include "../core/save_fields.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../core/config.hpp"
#include "../core/detmath.hpp"
#include "../core/file_io.hpp"
#include "../core/hash.hpp"
#include "../core/simd_branchless.hpp"
#include "../world/geometry_world.hpp"
#include "../ai/agent_ai.hpp"
#include "heat.hpp"

namespace gridfall::escalation {

using math::Vec3;

// ---------------------------------------------------------------------------
//  tunables (content/data/ordnance.cfg esc.* / custody.*, gameplay.cfg ai.*)
// ---------------------------------------------------------------------------
struct Tuning {
    uint32_t episode_reset_ticks = 720;
    uint32_t t1_patrol_units = 2;
    uint32_t t2_breachers = 4;
    float    t2_breacher_hp = 110.0f;
    int32_t  flash_fuse_ticks = 90;
    float    flash_radius_m = 8.0f;
    float    flash_seconds = 4.0f;
    int32_t  flash_cooldown_ticks = 600;
    uint32_t t3_suvs = 2;
    uint32_t t3_riflemen = 4;
    float    t3_rifleman_hp = 120.0f;
    float    t3_rifleman_armor_j = 100.0f;
    float    t4_orbit_radius_m = 10.0f;
    float    t4_searchlight_radius_m = 3.5f;
    float    t4_searchlight_slew_mps = 6.0f;
    int32_t  t4_sniper_lock_ticks = 120;
    int32_t  t5_burst_rounds = 5;
    int32_t  t5_burst_gap_ticks = 6;
    int32_t  t5_burst_cooldown_ticks = 90;
    float    t5_standoff_m = 14.0f;
    uint32_t t5_thermal_hunters = 2;
    float    t5_thermal_hp = 140.0f;
    float    t5_smoke_radius_m = 4.0f;
    int32_t  t5_smoke_ticks = 1200;
    float    t6_killsquad_hp = 240.0f;
    uint32_t t6_time_num = 9;
    uint32_t t6_time_den = 20;
    int32_t  t6_bombard_interval_ticks = 480;
    int32_t  t6_bombard_fuse_ticks = 150;
    float    t6_bombard_radius_m = 4.5f;
    float    t6_bombard_j = 2600.0f;
    int32_t  frag_fuse_ticks = 120;
    float    frag_radius_m = 4.5f;
    float    frag_j = 1400.0f;
    float    frag_cover_s = 4.0f;
    // threat matrix (vision)
    float    alert_seconds = 60.0f;
    float    evasion_contact_seconds = 6.0f;
    float    evasion_seconds = 45.0f;
    float    caution_seconds = 90.0f;
    // custody
    uint32_t custody_min_tier = 4;
    float    custody_radius_m = 2.5f;
    uint32_t custody_units = 2;
    float    custody_hp = 15.0f;
    int32_t  custody_display_ticks = 360;

    static Tuning from_config(const core::Config& c) noexcept {
        Tuning t;
        t.episode_reset_ticks = static_cast<uint32_t>(c.f32("esc.episode_reset_seconds", 12.0f) * 60.0f);
        t.t1_patrol_units = c.u32("esc.t1.patrol_units", 2);
        t.t2_breachers = c.u32("esc.t2.breachers", 4);
        t.t2_breacher_hp = c.f32("esc.t2.breacher_hp", 110.0f);
        t.flash_fuse_ticks = c.i32("esc.t2.flash_fuse_ticks", 90);
        t.flash_radius_m = c.f32("esc.t2.flash_radius_m", 8.0f);
        t.flash_seconds = c.f32("esc.t2.flash_seconds", 4.0f);
        t.flash_cooldown_ticks = c.i32("esc.t2.flash_cooldown_ticks", 600);
        t.t3_suvs = c.u32("esc.t3.suvs", 2);
        t.t3_riflemen = c.u32("esc.t3.riflemen", 4);
        t.t3_rifleman_hp = c.f32("esc.t3.rifleman_hp", 120.0f);
        t.t3_rifleman_armor_j = c.f32("esc.t3.rifleman_armor_j", 100.0f);
        t.t4_orbit_radius_m = c.f32("esc.t4.orbit_radius_m", 10.0f);
        t.t4_searchlight_radius_m = c.f32("esc.t4.searchlight_radius_m", 3.5f);
        t.t4_searchlight_slew_mps = c.f32("esc.t4.searchlight_slew_mps", 6.0f);
        t.t4_sniper_lock_ticks = c.i32("esc.t4.sniper_lock_ticks", 120);
        t.t5_burst_rounds = c.i32("esc.t5.burst_rounds", 5);
        t.t5_burst_gap_ticks = c.i32("esc.t5.burst_gap_ticks", 6);
        t.t5_burst_cooldown_ticks = c.i32("esc.t5.burst_cooldown_ticks", 90);
        t.t5_standoff_m = c.f32("esc.t5.standoff_m", 14.0f);
        t.t5_thermal_hunters = c.u32("esc.t5.thermal_hunters", 2);
        t.t5_thermal_hp = c.f32("esc.t5.thermal_hp", 140.0f);
        t.t5_smoke_radius_m = c.f32("esc.t5.smoke_radius_m", 4.0f);
        t.t5_smoke_ticks = static_cast<int32_t>(c.f32("esc.t5.smoke_seconds", 20.0f) * 60.0f);
        t.t6_killsquad_hp = c.f32("esc.t6.killsquad_hp", 240.0f);
        t.t6_time_num = std::max(1u, c.u32("esc.t6.killsquad_time_num", 9));
        t.t6_time_den = std::max(1u, c.u32("esc.t6.killsquad_time_den", 20));
        t.t6_bombard_interval_ticks = c.i32("esc.t6.bombard_interval_ticks", 480);
        t.t6_bombard_fuse_ticks = c.i32("esc.t6.bombard_fuse_ticks", 150);
        t.t6_bombard_radius_m = c.f32("esc.t6.bombard_radius_m", 4.5f);
        t.t6_bombard_j = c.f32("esc.t6.bombard_j", 2600.0f);
        t.frag_fuse_ticks = c.i32("esc.frag_fuse_ticks", 120);
        t.frag_radius_m = c.f32("esc.frag_radius_m", 4.5f);
        t.frag_j = c.f32("esc.frag_j", 1400.0f);
        t.frag_cover_s = c.f32("esc.frag_cover_ticks", 240.0f) / 60.0f;
        t.alert_seconds = c.f32("ai.alert_seconds", 60.0f);
        t.evasion_contact_seconds = c.f32("ai.evasion_contact_seconds", 6.0f);
        t.evasion_seconds = c.f32("ai.evasion_seconds", 45.0f);
        t.caution_seconds = c.f32("ai.caution_seconds", 90.0f);
        t.custody_min_tier = c.u32("custody.downed_min_tier", 4);
        t.custody_radius_m = c.f32("custody.surround_radius_m", 2.5f);
        t.custody_units = c.u32("custody.surround_units", 2);
        t.custody_hp = c.f32("custody.surround_hp", 15.0f);
        t.custody_display_ticks = c.i32("custody.display_ticks", 360);
        return t;
    }
};

// ---------------------------------------------------------------------------
//  sector threat matrix: the five-phase state of the whole sector (vision)
//
//    NORMAL    -> ALERT      a radio call completes (the sector alarm)
//    ALERT     -> EVASION    no living agent has seen or heard Kira for 6 s
//    EVASION   -> ALERT      any contact again
//    EVASION   -> SEARCHING  the 45 s evasion_timer runs out
//    NORMAL    -> SEARCHING  a corpse is found without seeing the shooter
//    SEARCHING -> ALERT      contact while the alarm net is still hot
//    SEARCHING -> NORMAL     caution_seconds at heat tier 0
//
//  alert_timer (60 s) is refreshed by every contact; when it runs out the
//  sector alarm lifts, so the next alarm needs a new radio call.
// ---------------------------------------------------------------------------
struct SectorThreat {
    uint8_t phase = ai::aistate::Normal;
    float   alert_timer = 0.0f;
    float   evasion_timer = 0.0f;
    float   caution_timer = 0.0f;
    float   hidden_s = 0.0f;            // seconds since any agent had contact
    Vec3    lkp{};
    uint8_t has_lkp = 0;
    uint32_t transitions = 0;

    [[nodiscard]] uint64_t hash() const noexcept {
        core::Hasher h;
        h.u32(phase); h.f32(alert_timer); h.f32(evasion_timer); h.f32(caution_timer);
        h.f32(hidden_s); h.f32(lkp.x); h.f32(lkp.y); h.f32(lkp.z); h.u32(has_lkp); h.u32(transitions);
        return h.value();
    }
};

[[nodiscard]] inline const char* phase_name(uint8_t p) noexcept {
    switch (p) {
        case ai::aistate::Normal: return "NORMAL";
        case ai::aistate::Detection: return "DETECTION";
        case ai::aistate::Alert: return "ALERT";
        case ai::aistate::Evasion: return "EVASION";
        case ai::aistate::Searching: return "SEARCHING";
        default: return "?";
    }
}

struct ThreatInputs {
    bool     alarm_raised = false;   // a radio call completed this tick
    bool     alarm_active = false;   // the net is hot
    uint32_t contacts = 0;           // agents with visual/acoustic contact
    bool     searchlight = false;    // the recon rotorcraft has her lit
    uint32_t bodies_found = 0;
    Vec3     player_pos{};
    uint32_t heat_tier = 0;
    float    dt = 1.0f / 60.0f;      // TG_WORLD seconds
};

struct ThreatResult {
    bool alarm_cleared = false;      // alert_timer ran out: drop the sector alarm
    bool changed = false;
};

// Pure: advances the sector state by one tick.
inline ThreatResult step_threat(SectorThreat& s, const ThreatInputs& in, const Tuning& t) noexcept {
    using namespace ai::aistate;
    ThreatResult r{};
    const uint8_t before = s.phase;
    const bool contact = in.contacts > 0 || in.searchlight;
    if (contact) {
        s.hidden_s = 0.0f;
        s.lkp = in.player_pos;
        s.has_lkp = 1;
    } else {
        s.hidden_s += in.dt;
    }
    if (in.alarm_raised) {
        s.phase = Alert;
        s.alert_timer = t.alert_seconds;
        if (!s.has_lkp) { s.lkp = in.player_pos; s.has_lkp = 1; }
    }
    switch (s.phase) {
        case Alert:
            if (contact) s.alert_timer = t.alert_seconds;
            if (!contact && s.hidden_s >= t.evasion_contact_seconds) {
                s.phase = Evasion;
                s.evasion_timer = t.evasion_seconds;
            }
            break;
        case Evasion:
            if (contact) {
                s.phase = Alert;
                s.alert_timer = t.alert_seconds;
            } else {
                s.evasion_timer -= in.dt;
                if (s.evasion_timer <= 0.0f) {
                    s.evasion_timer = 0.0f;
                    s.phase = Searching;
                    s.caution_timer = t.caution_seconds;
                }
            }
            break;
        case Searching:
            if (contact && in.alarm_active) {
                s.phase = Alert;
                s.alert_timer = t.alert_seconds;
            } else if (in.heat_tier == 0) {
                s.caution_timer -= in.dt;
                if (s.caution_timer <= 0.0f) { s.caution_timer = 0.0f; s.phase = Normal; }
            }
            break;
        default:   // Normal
            if (in.bodies_found > 0) {
                s.phase = Searching;
                s.caution_timer = t.caution_seconds;
            }
            break;
    }
    if (s.alert_timer > 0.0f && s.phase != Alert) {
        s.alert_timer -= in.dt;
        if (s.alert_timer <= 0.0f) { s.alert_timer = 0.0f; r.alarm_cleared = in.alarm_active; }
    } else if (s.phase == Alert && !contact) {
        s.alert_timer = std::max(0.0f, s.alert_timer - in.dt);
    }
    r.changed = s.phase != before;
    if (r.changed) ++s.transitions;
    return r;
}

// ---------------------------------------------------------------------------
//  thrown ordnance: flashbangs, frags, smoke canisters (Grid only)
// ---------------------------------------------------------------------------
inline constexpr uint32_t kMaxThrowables = 16;
struct Throwables {
    std::array<Vec3, kMaxThrowables> pos{};
    std::array<Vec3, kMaxThrowables> vel{};
    std::array<int32_t, kMaxThrowables> fuse{};      // TG_WORLD ticks until it goes off
    std::array<uint8_t, kMaxThrowables> kind{};      // ai::GadgetKind, 0 = free slot
    std::array<uint32_t, kMaxThrowables> owner{};
    uint32_t thrown = 0;

    // Lobs from `from` to land on `to` after `flight_s` seconds (ballistic).
    uint32_t spawn(ai::GadgetKind k, Vec3 from, Vec3 to, int32_t fuse_ticks, uint32_t who, float gravity) noexcept {
        for (uint32_t i = 0; i < kMaxThrowables; ++i) {
            if (kind[i] != 0) continue;
            const float d = math::distance_xz(from, to);
            const float flight = math::branchless_clamp(0.35f + d * 0.06f, 0.4f, 1.3f);
            kind[i] = static_cast<uint8_t>(k);
            pos[i] = from;
            vel[i] = Vec3{(to.x - from.x) / flight, (to.y - from.y) / flight + 0.5f * gravity * flight,
                          (to.z - from.z) / flight, 0.0f};
            fuse[i] = fuse_ticks;
            owner[i] = who;
            ++thrown;
            return i;
        }
        return 0xFFFFFFFFu;
    }

    // Integrates every live canister by one TG_WORLD step. Bounces off solid
    // boxes and the floor; returns how many fuses ran out (their slots keep
    // `fuse == 0` until the caller detonates and frees them).
    uint32_t step(const world::GeometryWorld& geo, float dt, uint32_t world_steps, float gravity) noexcept {
        uint32_t due = 0;
        for (uint32_t i = 0; i < kMaxThrowables; ++i) {
            if (kind[i] == 0 || fuse[i] <= 0) continue;
            vel[i].y -= gravity * dt;
            const Vec3 d{vel[i].x * dt, vel[i].y * dt, vel[i].z * dt, 0.0f};
            const float len = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
            if (len > 1e-5f) {
                const Vec3 dir{d.x / len, d.y / len, d.z / len, 0.0f};
                const world::Hit h = geo.raycast(pos[i], dir, len);
                if (h.hit) {
                    pos[i] = Vec3{h.point.x - dir.x * 0.05f, h.point.y - dir.y * 0.05f + 0.02f,
                                  h.point.z - dir.z * 0.05f, 0.0f};
                    // dead bounce: lose most of the energy, stay put
                    vel[i] = Vec3{vel[i].x * -0.25f, std::fabs(vel[i].y) * 0.2f, vel[i].z * -0.25f, 0.0f};
                } else {
                    pos[i] = Vec3{pos[i].x + d.x, pos[i].y + d.y, pos[i].z + d.z, 0.0f};
                }
            }
            fuse[i] -= static_cast<int32_t>(world_steps);
            if (fuse[i] <= 0) { fuse[i] = 0; ++due; }
        }
        return due;
    }

    void free_slot(uint32_t i) noexcept { kind[i] = 0; fuse[i] = 0; }

    [[nodiscard]] uint64_t hash() const noexcept {
        core::Hasher h;
        h.u32(thrown);
        for (uint32_t i = 0; i < kMaxThrowables; ++i) {
            h.u32(kind[i]);
            if (!kind[i]) continue;
            h.f32(pos[i].x); h.f32(pos[i].y); h.f32(pos[i].z);
            h.f32(vel[i].x); h.f32(vel[i].y); h.f32(vel[i].z);
            h.i32(fuse[i]); h.u32(owner[i]);
        }
        return h.value();
    }
};

// ---------------------------------------------------------------------------
//  bombardment markers (tier 6): telegraphed, then a heavy blast
// ---------------------------------------------------------------------------
inline constexpr uint32_t kMaxStrikes = 4;
struct Strikes {
    std::array<Vec3, kMaxStrikes> pos{};
    std::array<int32_t, kMaxStrikes> fuse{};         // 0 = free
    uint32_t called = 0;
    uint32_t impacts = 0;

    bool call(Vec3 p, int32_t fuse_ticks) noexcept {
        for (uint32_t i = 0; i < kMaxStrikes; ++i) {
            if (fuse[i] > 0) continue;
            pos[i] = p;
            fuse[i] = fuse_ticks;
            ++called;
            return true;
        }
        return false;
    }
    [[nodiscard]] uint64_t hash() const noexcept {
        core::Hasher h;
        h.u32(called); h.u32(impacts);
        for (uint32_t i = 0; i < kMaxStrikes; ++i) { h.i32(fuse[i]); h.f32(pos[i].x); h.f32(pos[i].z); }
        return h.value();
    }
};

// ---------------------------------------------------------------------------
//  the wave director's own state (what has deployed in this pursuit episode)
// ---------------------------------------------------------------------------
struct Director {
    uint32_t wave_mask = 0;           // bit t set = tier-t wave deployed this episode
    uint32_t calm_ticks = 0;          // consecutive ticks at heat tier 0
    uint32_t episodes = 0;
    uint32_t waves_deployed = 0;
    uint32_t units_spawned = 0;
    uint32_t vehicles_spawned = 0;
    uint32_t replacements = 0;
    int32_t  bombard_cd = 0;
    std::array<uint32_t, 7> deploy_tick{};   // tick each tier's wave went out (0 = never)

    [[nodiscard]] bool deployed(uint32_t tier) const noexcept { return (wave_mask >> tier) & 1u; }
    [[nodiscard]] uint64_t hash() const noexcept {
        core::Hasher h;
        h.u32(wave_mask); h.u32(calm_ticks); h.u32(episodes); h.u32(waves_deployed);
        h.u32(units_spawned); h.u32(vehicles_spawned); h.u32(replacements); h.i32(bombard_cd);
        for (uint32_t v : deploy_tick) h.u32(v);
        return h.value();
    }
};

// Sector entry points, read from the mission's marker volumes.
struct Markers {
    std::vector<Vec3> portals;
    std::vector<Vec3> roadblocks;
    std::vector<Vec3> lz;
    GF_SAVE_FIELDS(portals, roadblocks, lz)
};

// Index of the portal a wave should use: the farthest from Kira (out of her
// sight), rotated by tier so consecutive waves come from different roads.
[[nodiscard]] inline uint32_t pick_portal(const std::vector<Vec3>& portals, Vec3 player, uint32_t tier) noexcept {
    const uint32_t n = static_cast<uint32_t>(portals.size());
    if (n == 0) return 0xFFFFFFFFu;
    // rank by distance (desc), ties to the lower index - deterministic
    std::array<uint32_t, 16> order{};
    const uint32_t m = n < 16 ? n : 16;
    for (uint32_t i = 0; i < m; ++i) order[i] = i;
    for (uint32_t i = 1; i < m; ++i) {
        uint32_t j = i;
        while (j > 0 && math::distance_xz(portals[order[j]], player) > math::distance_xz(portals[order[j - 1]], player)) {
            const uint32_t tmp = order[j]; order[j] = order[j - 1]; order[j - 1] = tmp;
            --j;
        }
    }
    uint32_t far_count = 0;
    for (uint32_t i = 0; i < m; ++i) far_count += math::distance_xz(portals[order[i]], player) > 10.0f ? 1u : 0u;
    if (far_count == 0) far_count = m;
    return order[tier % far_count];
}

// ---------------------------------------------------------------------------
//  EXTRADITED / CUSTODY LOCK: the charge sheet and the arrest telemetry
// ---------------------------------------------------------------------------
inline constexpr uint32_t kMaxCharges = 12;

struct ChargeRule {
    char    title[96]{};
    uint8_t source = 0;      // 0..6 heat::Evidence lifetime total, 7 = kills, 8 = collateral units
    float   per_count = 1.0f;
};

struct ChargeSheet {
    char prosecutor[64] = "Cameron Phoenix";
    char office[96] = "East Island District Attorney";
    std::array<ChargeRule, kMaxCharges> rules{};
    uint32_t rule_count = 0;

    // content/data/arrest_charges.txt:   charge <source> <per_count> <title...>
    bool load(const char* path) noexcept {
        std::vector<uint8_t> buf;
        if (core::read_file_bytes(path, buf, std::size_t{1} << 16) != core::ReadStatus::Ok) return false;
        std::string text(reinterpret_cast<const char*>(buf.data()), buf.size());
        size_t at = 0;
        rule_count = 0;
        while (at < text.size()) {
            size_t eol = text.find('\n', at);
            if (eol == std::string::npos) eol = text.size();
            std::string line = text.substr(at, eol - at);
            at = eol + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            auto value_after = [&](const char* key) -> std::string {
                const size_t k = std::strlen(key);
                if (line.compare(0, k, key) != 0) return {};
                size_t p = line.find('=', k);
                if (p == std::string::npos) return {};
                ++p;
                while (p < line.size() && line[p] == ' ') ++p;
                return line.substr(p);
            };
            std::string v = value_after("prosecutor");
            if (!v.empty()) { std::snprintf(prosecutor, sizeof prosecutor, "%s", v.c_str()); continue; }
            v = value_after("office");
            if (!v.empty()) { std::snprintf(office, sizeof office, "%s", v.c_str()); continue; }
            if (line.compare(0, 7, "charge ") == 0 && rule_count < kMaxCharges) {
                char src[24] = {};
                float per = 1.0f;
                int consumed = 0;
                if (std::sscanf(line.c_str() + 7, "%23s %f %n", src, &per, &consumed) < 2) continue;
                ChargeRule& r = rules[rule_count];
                r.per_count = per > 0.0f ? per : 1.0f;
                r.source = source_from_name(src);
                std::snprintf(r.title, sizeof r.title, "%s", line.c_str() + 7 + consumed);
                ++rule_count;
            }
        }
        return rule_count > 0;
    }

    [[nodiscard]] static uint8_t source_from_name(const char* s) noexcept {
        for (uint8_t i = 0; i < 7; ++i) if (std::strcmp(s, heat::kEvidenceNames[i]) == 0) return i;
        if (std::strcmp(s, "kills") == 0) return 7;
        if (std::strcmp(s, "grid_units") == 0) return 8;
        return 0;
    }
};

struct ChargeLine { uint8_t rule = 0; uint16_t counts = 0; };

struct ArrestReport {
    uint64_t tick = 0;
    uint32_t heat_tier = 0;
    uint32_t peak_tier = 0;
    float    evidence_score = 0.0f;
    uint32_t kills = 0;
    uint32_t grid_units_killed = 0;    // escalation-wave units (wave >= 1)
    uint32_t collateral = 0;           // civilian / collateral casualties (evidence units)
    uint32_t structures = 0;           // structural members destroyed
    uint32_t alarms = 0;
    uint8_t  cause = 0;                // 1 = downed at high heat, 2 = surrounded
    uint32_t charge_count = 0;
    std::array<ChargeLine, kMaxCharges> charges{};
    uint32_t total_counts = 0;
    uint32_t checkpoint = 0;           // which stealth checkpoint Kira is returned to
};

// Builds the arrest telemetry from cumulative evidence + kill counters.
inline ArrestReport build_report(const ChargeSheet& sheet, const heat::HeatLadder& heat,
                                 uint32_t kills, uint32_t grid_units_killed, uint32_t structures,
                                 uint32_t alarms, uint64_t tick, uint8_t cause, uint32_t checkpoint) noexcept {
    ArrestReport r{};
    r.tick = tick;
    r.heat_tier = heat.tier();
    r.peak_tier = heat.peak_tier();
    r.evidence_score = heat.score();
    r.kills = kills;
    r.grid_units_killed = grid_units_killed;
    r.collateral = static_cast<uint32_t>(heat.lifetime(heat::Evidence::Collateral) + 0.5f);
    r.structures = structures;
    r.alarms = alarms;
    r.cause = cause;
    r.checkpoint = checkpoint;
    for (uint32_t i = 0; i < sheet.rule_count && r.charge_count < kMaxCharges; ++i) {
        const ChargeRule& rule = sheet.rules[i];
        float amount = 0.0f;
        if (rule.source < 7) amount = heat.lifetime(static_cast<heat::Evidence>(rule.source));
        else if (rule.source == 7) amount = static_cast<float>(kills);
        else amount = static_cast<float>(grid_units_killed);
        const uint32_t counts = static_cast<uint32_t>(amount / rule.per_count);
        if (counts == 0) continue;
        r.charges[r.charge_count++] = {static_cast<uint8_t>(i), static_cast<uint16_t>(std::min(counts, 999u))};
        r.total_counts += std::min(counts, 999u);
    }
    return r;
}

} // namespace gridfall::escalation
