// ===========================================================================
//  ai/agent_ai.hpp - perception -> concept brain -> squad -> nav -> locomotion
//
//  Phase order inside update():
//     1. perception: facing-based vision cone (70 deg / 25 m in NORMAL and
//        DETECTION, 110 deg / 40 m once the sector is hunting), multi-ray
//        sight, smoke occlusion, thermal optics, searchlight, hearing,
//        gunshot and corpse discovery
//     2. five-phase state: the agent's own suspicion folded with the sector
//        phase (NORMAL 0x01, DETECTION 0x02, ALERT 0x04, EVASION 0x08,
//        SEARCHING 0x10 - Project Scorpion vision, WS-3)
//     3. concept brain evaluation (inspectable, steerable)
//     4. squad coordination (radio operator, flank slots, gadgets)
//     5. navigation (path request/solve, stuck detection, wall breaching)
//     6. locomotion (swept capsule, same mover as the player)
//
//  Kill-squad elites (GRID ATU) run on their own time group while Kira is in
//  Venom: 0.45x, between the world's 0.20x and her 0.65x (vision, tier 5/6).
//
//  Everything reads/writes the ECS: agent state is hashed by the determinism
//  gate, while derived caches (paths) live in AgentScratch and are excluded.
//
//  Optional: a BeliefGrid (ai/bayesian_ace_evaluator.hpp) receives what each
//  Grid agent's sensor channels picked up this tick - sightings and gunshots
//  (empirical), other noises and bodies (pseudo), relayed witness reports
//  (anecdotal) and "nothing here" from a guard standing on the spot. It only
//  listens; no decision below reads it.
// ===========================================================================
#pragma once

#include <cstdint>
#include <cmath>
#include <cstring>

#include "../core/ecs.hpp"
#include "../core/detmath.hpp"
#include "../core/simd_branchless.hpp"
#include "../world/geometry_world.hpp"
#include "../nav/navmesh.hpp"
#include "../physics/movement.hpp"
#include "concept_brain.hpp"
#include "bayesian_ace_evaluator.hpp"

namespace gridfall::ai {

using math::Vec3;

inline constexpr uint32_t kMaxAgents = 256;   // AgentSoA ceiling (vision: MAX_AGENTS = 256)

// Five-phase AI state names from the original design, kept as bit flags.
namespace aistate {
inline constexpr uint8_t Normal     = 0x01;
inline constexpr uint8_t Detection  = 0x02;
inline constexpr uint8_t Alert      = 0x04;
inline constexpr uint8_t Evasion    = 0x08;
inline constexpr uint8_t Searching  = 0x10;
} // namespace aistate

enum class Role : uint8_t {
    Guard = 0, RadioOperator = 1, Heavy = 2, AtuElite = 3,
    Breacher = 4,        // tier-2 QRF: SMG + flashbangs
    Rifleman = 5,        // tier-3 strike force: carbine + ballistic vest
    ThermalHunter = 6,   // tier-5 siege: thermal optics, smoke, breaching charges
    // --- WS-5 campaign bosses and Delta Squad --------------------------------
    Phantom = 7,         // optical camouflage, sprint augment, flanks to CQC range; never shoots
    Raptor = 8,          // 650 HP armoured heavy, stagger immune, carbine
    Winters = 9,         // General Bentley Winters: commands from the sanctum, never shoots
    Reaper = 10,         // Dante "Reaper" Riverside, Delta Squad lead (team 2), carbine
};

[[nodiscard]] inline bool is_boss(uint8_t role) noexcept { return role >= 7 && role <= 9; }
// Health.flags bits owned by the campaign (WS-5)
inline constexpr uint8_t kFlagCamo = 0x10u;       // PHANTOM's optical camouflage is up
inline constexpr uint8_t kFlagHoldFire = 0x20u;   // a Sheriff's cordon unit: arrests, never shoots

[[nodiscard]] inline bool is_thermal(uint8_t role) noexcept { return role == static_cast<uint8_t>(Role::ThermalHunter); }

// What an agent wants the simulation to throw or blow up this tick (the AI
// never spawns anything itself; it only states intent).
enum class GadgetKind : uint8_t { Flashbang = 1, Frag = 2, Smoke = 3 };
struct GadgetRequest {
    uint32_t   entity = 0xFFFFFFFFu;
    GadgetKind kind = GadgetKind::Flashbang;
    Vec3       origin{};
    Vec3       target{};
};
inline constexpr uint32_t kMaxGadgetRequests = 8;

// Smoke clouds block sight lines (not thermal optics). Spheres that grow to
// full radius over their first second.
struct SmokeCloud { Vec3 c{}; float radius = 0.0f; int32_t ticks_left = 0; int32_t age = 0; };
inline constexpr uint32_t kMaxSmoke = 8;
struct SmokeField {
    SmokeCloud cloud[kMaxSmoke]{};
    [[nodiscard]] float radius_of(const SmokeCloud& s) const noexcept {
        const float grow = std::min(1.0f, static_cast<float>(s.age) / 60.0f);
        const float fade = std::min(1.0f, static_cast<float>(s.ticks_left) / 120.0f);
        return s.radius * grow * (0.6f + 0.4f * fade);
    }
    // Does the segment a->b pass through any live cloud?
    [[nodiscard]] bool blocks(Vec3 a, Vec3 b) const noexcept {
        for (const SmokeCloud& s : cloud) {
            if (s.ticks_left <= 0) continue;
            const float r = radius_of(s);
            const Vec3 ab{b.x - a.x, b.y - a.y, b.z - a.z, 0.0f};
            const Vec3 ac{s.c.x - a.x, s.c.y - a.y, s.c.z - a.z, 0.0f};
            const float len2 = ab.x * ab.x + ab.y * ab.y + ab.z * ab.z;
            float t = len2 > 1e-6f ? (ac.x * ab.x + ac.y * ab.y + ac.z * ab.z) / len2 : 0.0f;
            t = math::branchless_clamp(t, 0.0f, 1.0f);
            const float px = a.x + ab.x * t - s.c.x, py = a.y + ab.y * t - s.c.y, pz = a.z + ab.z * t - s.c.z;
            if (px * px + py * py + pz * pz <= r * r) return true;
        }
        return false;
    }
};

// Derived per-agent cache. Deterministic, but excluded from the state hash
// because it is fully recomputed from hashed state (documented in STATUS.md).
// A request for the simulation to spawn a hostile projectile (the AI never
// touches the ballistics pool directly; it only expresses intent).
struct FireRequest {
    uint32_t entity = ecs::kNullEntity.index;
    uint32_t ordinal = 0;
    Vec3     origin{};
    Vec3     aim{};
    uint8_t  weapon = 1;    // ballistic::WeaponId used by Grid infantry
    uint8_t  team = 1;      // shooter's side: 1 GRID, 2 Delta Squad (WS-5)
};

struct AgentScratch {
    Vec3     path[16]{};
    uint32_t path_count = 0;
    uint32_t path_cursor = 0;
    uint32_t path_cut = 0;      // 1: path[] holds only the first 16 corners of a longer route
                                // (sits in what was padding before patrol[]: sizeof is unchanged)
    Vec3     patrol[4]{};
    uint32_t patrol_count = 0;
    uint32_t patrol_cursor = 0;
    uint32_t goal_entity = 0xFFFFFFFFu;
    uint64_t next_path_tick = 0;
    Vec3     last_pos{};
    float    stuck_seconds = 0.0f;
    float    concept_acts[kConceptCount]{};
    float    logits[kConceptCount]{};        // raw encoder output (pre-steering)
    float    steer_add[kConceptCount]{};     // per-agent steering (terror, gadgets)
    float    steer_mul[kConceptCount]{};     // per-agent ablation
    uint8_t  steer_initialised = 0;
    uint32_t concept_id = C_PATROL;
    float    hold_seconds = 0.0f;
    float    facing_yaw = 0.0f;
};

struct AiContext {
    const world::GeometryWorld* geo = nullptr;
    nav::NavGrid*               nav = nullptr;
    const SmokeField*           smoke = nullptr;   // may be null (no smoke in the sector)
    Vec3    player_pos{};
    float   player_yaw = 0.0f;              // Kira's facing (PHANTOM flanks to her back)
    float   phantom_sprint_mult = 1.6f;     // boss.phantom_sprint_mult
    float   phantom_flank_m = 1.1f;         // boss.phantom_flank_m: how far behind her he aims
    float   raptor_speed_mult = 0.85f;      // boss.raptor_speed_mult
    float   player_light = 0.30f;
    float   player_speed = 0.0f;
    bool    player_crouched = false;
    bool    player_alive = true;
    bool    player_venom = false;
    uint8_t player_disguise = 0;
    uint32_t heat_tier = 0;
    bool    alarm_active = false;
    uint64_t tick = 0;
    int32_t  fire_cooldown_ticks = 70;      // ai.fire_cooldown_ticks
    int32_t  fire_cooldown_jitter = 26;     // ai.fire_cooldown_jitter
    float   world_dt = 1.0f / 60.0f;    // TG_WORLD-scaled seconds for this tick
    // tuning (from gameplay.cfg)
    float   sight_range = 22.0f;
    float   hard_sight_range = 9.0f;
    float   hearing_radius = 14.0f;
    float   detection_per_second = 1.35f;
    float   decay_per_second = 0.35f;
    float   alert_suspicion = 1.0f;
    float   player_dt = 1.0f / 60.0f;   // TG_PLAYER-scaled dt (counter-Venom)
    // last noise event (firing, sprint footsteps, structural collapse)
    Vec3    noise_pos{};
    float   noise_strength = 0.0f;      // 0 = silent
    // steering overrides applied to every agent this tick (gadgets)
    const float* global_steer_add = nullptr;
    const float* global_steer_mul = nullptr;

    // --- five-phase threat matrix (vision, WS-3) ---------------------------
    float   cone_normal_cos = 0.8191520f;   // cosine of half the 70 deg cone
    float   cone_search_cos = 0.5735764f;   // cosine of half the 110 deg cone
    float   range_search = 40.0f;
    float   search_speed_mult = 1.35f;
    float   gunshot_alert_loudness = 0.6f;
    uint8_t sector_phase = 0x01;            // aistate::* for the whole sector
    Vec3    sector_lkp{};                   // last confirmed position of Kira
    float   sector_hidden_s = 0.0f;         // seconds since any agent had contact
    bool    searchlight_lit = false;        // a recon rotorcraft has her in its beam
    float   player_flash = 0.0f;            // 0..1 flashbang blindness on Kira
    float   elite_dt = 1.0f / 60.0f;        // kill-squad time group (0.45x in Venom)
    uint32_t world_steps = 1;               // whole TG_WORLD ticks elapsed this tick
    uint32_t elite_steps = 1;               // whole kill-squad ticks elapsed this tick
    int32_t flash_cooldown_ticks = 600;
    float   frag_cover_s = 4.0f;            // Kira hidden this long in ALERT -> frags
};

inline constexpr uint32_t kMaxFireRequests = 24;

struct AiOutcome {
    uint32_t radio_completions = 0;   // sector alarms raised this tick
    uint32_t agents_alerted = 0;
    uint32_t path_requests = 0;
    uint32_t fire_count = 0;
    FireRequest fires[kMaxFireRequests]{};
    uint32_t counter_venom_active = 0;   // ATU elites running their own Venom
    // threat matrix inputs for the simulation
    uint32_t contacts = 0;               // agents that saw/heard Kira this tick
    uint32_t sightings = 0;              // ... of which actually saw her
    uint32_t gunshot_alerts = 0;         // agents snapped to ALERT by an unsuppressed shot
    uint32_t bodies_found = 0;           // corpses discovered this tick
    Vec3     body_pos{};
    uint32_t gadget_count = 0;
    GadgetRequest gadgets[kMaxGadgetRequests]{};
    uint32_t breach_box = 0xFFFFFFFFu;   // a thermal hunter wants this wall gone
    uint32_t breach_entity = 0xFFFFFFFFu;
};

class AgentAi {
public:
    // Interrupts an in-progress radio call (player silenced the operator,
    // EMP jammer, CQC takedown). Returns true if a call was actually aborted.
    static bool interrupt_radio(ecs::World& w, ecs::Entity e) noexcept {
        auto* per = w.get<ecs::Perception>(e);
        if (!per || per->radio_timer_ticks <= 0) return false;
        per->radio_timer_ticks = 0;
        return true;
    }

    static void apply_steering(ConceptBrain& brain, uint32_t concept_index, float add, float mul) noexcept {
        brain.steer_add[concept_index] = add;
        brain.steer_mul[concept_index] = mul;
    }

    static AiOutcome update(ecs::World& w, ConceptBrain& brain, const AiContext& ctx,
                            AgentScratch* scratch, uint32_t scratch_stride, BeliefGrid* belief = nullptr) {
        AiOutcome out{};
        out.radio_completions = 0;

        auto& tf = w.pool<ecs::Transform>();
        auto& vel = w.pool<ecs::Velocity>();

        // One radio call per sector at a time: the squad lead who reaches for
        // the radio first owns the 1.5 s window; any other operator waits until
        // that call ends (completed or cut). Two overlapping windows would make
        // the vision's "kill the caller and the alarm is aborted" impossible.
        uint32_t calls_live = 0;
        {
            const auto& pp = w.pool<ecs::Perception>();
            for (uint32_t k = 0; k < pp.count; ++k) {
                const ecs::Entity pe = pp.entity_at(k);
                const auto* php = w.get<ecs::Health>(pe);
                if (pp.data[k].radio_timer_ticks > 0 && php && php->current > 0.0f) ++calls_live;
            }
        }

        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            auto* per = w.get<ecs::Perception>(e);
            auto* st  = w.get<ecs::AgentState>(e);
            auto* hp  = w.get<ecs::Health>(e);
            if (!per || !st || !hp) continue;               // not an agent (player, props)
            if (hp->current <= 0.0f) continue;
            if (hp->flags & 0x08u) continue;                // locked in Kira's CQC grapple (WS-4)

            AgentScratch& sc = scratch[e.index * scratch_stride];
            if (!sc.steer_initialised) {
                for (uint32_t c = 0; c < kConceptCount; ++c) { sc.steer_add[c] = 0.0f; sc.steer_mul[c] = 1.0f; }
                sc.steer_initialised = 1;
            }
            // Terror decays by ~1% of its peak per tick, so a nearby dismemberment
            // pins a squad for roughly 2-3 seconds before they recover.
            sc.steer_add[C_TERROR_FLINCH] *= 0.988f;
            if (sc.steer_add[C_TERROR_FLINCH] < 0.01f) sc.steer_add[C_TERROR_FLINCH] = 0.0f;
            // RAPTOR is stagger immune: terror never pins him (WS-5)
            if (st->role == static_cast<uint8_t>(Role::Raptor)) sc.steer_add[C_TERROR_FLINCH] = 0.0f;
            Vec3& pos = *reinterpret_cast<Vec3*>(tf.data[i].pos);

            // Kill-squad elites advance on their own time group during Venom.
            const bool is_atu = (st->is_atu != 0) || (st->role == static_cast<uint8_t>(Role::AtuElite));
            st->counter_venom = (is_atu && ctx.player_venom) ? 1 : 0;
            if (st->counter_venom) ++out.counter_venom_active;
            const float adt = st->counter_venom ? ctx.elite_dt : ctx.world_dt;
            const uint32_t steps = st->counter_venom ? ctx.elite_steps : ctx.world_steps;
            const bool thermal = is_thermal(st->role);
            const bool grid_side = hp->team != 2;

            // ---- 1. perception --------------------------------------------
            // The cone and range follow the SECTOR phase: once the Grid is
            // hunting (ALERT / EVASION / SEARCHING) every guard sweeps wider.
            const bool hunting = (ctx.sector_phase & (aistate::Alert | aistate::Evasion | aistate::Searching)) != 0;
            const float range = hunting ? ctx.range_search : ctx.sight_range;
            const float cone_cos = hunting ? ctx.cone_search_cos : ctx.cone_normal_cos;
            const float dist = math::distance_xz(pos, ctx.player_pos);
            float sight_conf = 0.0f;
            if (ctx.player_alive && dist <= range) {
                float fs, fc;
                detmath::sincos(per->facing, fs, fc);
                const float inv = dist > 1e-4f ? 1.0f / dist : 0.0f;
                const float cosang = ((ctx.player_pos.x - pos.x) * fs + (ctx.player_pos.z - pos.z) * fc) * inv;
                // inside 1.2 m a guard feels you whatever way he faces
                if (cosang >= cone_cos || dist < 1.2f) {
                    sight_conf = sample_visibility(*ctx.geo, pos, ctx.player_pos, dist);
                    if (sight_conf > 0.0f && !thermal && ctx.smoke &&
                        ctx.smoke->blocks({pos.x, pos.y + 1.6f, pos.z, 0.0f},
                                          {ctx.player_pos.x, ctx.player_pos.y + 1.2f, ctx.player_pos.z, 0.0f})) {
                        sight_conf = 0.0f;                     // smoke: only thermal optics see through
                    }
                    const float range_f = 1.0f - math::branchless_clamp(
                        (dist - ctx.hard_sight_range) / std::max(0.01f, range - ctx.hard_sight_range), 0.0f, 1.0f);
                    const float posture = ctx.player_crouched ? 0.45f : 1.0f;
                    const float motion  = 0.55f + 0.45f * math::branchless_clamp(ctx.player_speed / 7.0f, 0.0f, 1.0f);
                    // thermal optics ignore darkness and uniforms; a searchlight floods her
                    const float lit     = (thermal || ctx.searchlight_lit) ? 1.0f : ctx.player_light;
                    const float light   = 0.20f + 0.80f * lit;
                    const float disg    = (ctx.player_disguise > 0 && !thermal) ? 0.55f : 1.0f;
                    sight_conf *= range_f * posture * motion * light * disg;
                }
            }

            // hearing: attenuated by geometry (portal graph stand-in for M1)
            float heard = 0.0f;
            if (ctx.noise_strength > 0.0f) {
                const float nd = math::distance_xz(pos, ctx.noise_pos);
                if (nd < ctx.hearing_radius) {
                    const bool blocked = ctx.geo->line_blocked({pos.x, pos.y + 1.5f, pos.z, 0.0f},
                                                               {ctx.noise_pos.x, ctx.noise_pos.y + 1.0f, ctx.noise_pos.z, 0.0f});
                    const float atten = blocked ? 0.25f : 1.0f;
                    heard = ctx.noise_strength * atten * (1.0f - nd / ctx.hearing_radius);
                }
            }

            const bool saw = sight_conf > 0.02f;
            if (saw) {
                per->suspicion += sight_conf * ctx.detection_per_second * adt;
                per->last_known_pos[0] = ctx.player_pos.x;
                per->last_known_pos[1] = ctx.player_pos.y;
                per->last_known_pos[2] = ctx.player_pos.z;
                per->stimulus_pos[0] = ctx.player_pos.x;
                per->stimulus_pos[1] = ctx.player_pos.y;
                per->stimulus_pos[2] = ctx.player_pos.z;
            } else {
                per->suspicion -= ctx.decay_per_second * adt;
            }
            if (heard > 0.02f) {
                per->stimulus_pos[0] = ctx.noise_pos.x;
                per->stimulus_pos[1] = ctx.noise_pos.y;
                per->stimulus_pos[2] = ctx.noise_pos.z;
                // an unsuppressed gunshot inside hearing range is an ALERT on its own
                if (ctx.noise_strength >= ctx.gunshot_alert_loudness && heard > 0.08f &&
                    per->suspicion < ctx.alert_suspicion) {
                    per->suspicion = ctx.alert_suspicion;
                    per->last_known_pos[0] = ctx.noise_pos.x;
                    per->last_known_pos[1] = ctx.noise_pos.y;
                    per->last_known_pos[2] = ctx.noise_pos.z;
                    if (grid_side) ++out.gunshot_alerts;
                }
            }
            per->suspicion += heard * 0.5f;
            per->suspicion = math::branchless_clamp(per->suspicion, 0.0f, 1.5f);
            per->confidence = math::branchless_clamp(per->suspicion, 0.0f, 1.0f);
            if (per->suspicion > 0.5f) per->witness = 1;   // the Grid has now seen you
            per->contact = (saw || heard > 0.05f) ? 1 : 0;
            // Delta Squad is not the Grid: what Reaper's people see never
            // feeds the Grid's threat matrix or its evidence ladder (WS-5)
            if (per->contact && grid_side) ++out.contacts;
            if (saw && grid_side) ++out.sightings;

            // corpse discovery (staggered: each agent looks every 15 ticks)
            if (!hunting && ((e.index + static_cast<uint32_t>(ctx.tick)) % 15u) == 0u) {
                Vec3 body{};
                if (spot_body(w, *ctx.geo, pos, per->facing, ctx.cone_search_cos, body)) {
                    per->stimulus_pos[0] = body.x; per->stimulus_pos[1] = body.y; per->stimulus_pos[2] = body.z;
                    // already suspicious + a body = ALERT; otherwise investigate it
                    per->suspicion = (per->confidence > 0.30f) ? ctx.alert_suspicion : std::max(per->suspicion, 0.45f);
                    per->confidence = math::branchless_clamp(per->suspicion, 0.0f, 1.0f);
                    if (grid_side) {
                        ++out.bodies_found;
                        out.body_pos = body;
                        // a body says Kira WAS here: acoustic-grade evidence, not a sighting
                        if (belief) belief->observe(body.x, body.z, belief->tuning().lr_body, EvidenceTier::Pseudo);
                    }
                }
            }

            // ---- 2. five-phase state --------------------------------------
            // The agent's own perception, folded with the sector phase. Low HP
            // no longer forces a state: fleeing is the brain's C_EVADE concept.
            uint8_t new_state;
            if (per->suspicion >= ctx.alert_suspicion)                 new_state = aistate::Alert;
            else if (ctx.sector_phase == aistate::Alert)               new_state = aistate::Alert;
            else if (ctx.sector_phase == aistate::Evasion)             new_state = aistate::Evasion;
            else if (per->confidence > 0.30f)                          new_state = aistate::Detection;
            else if (ctx.sector_phase == aistate::Searching)           new_state = aistate::Searching;
            else if (per->witness && per->suspicion > 0.05f)           new_state = aistate::Searching;
            // escalation units are a pursuit: while the heat is up they hunt,
            // they never fall back into a garrison patrol
            else if (st->wave != 0 && ctx.heat_tier > 0)               new_state = aistate::Searching;
            else                                                       new_state = aistate::Normal;
            per->state = new_state;

            // ---- 3. concept brain -----------------------------------------
            float sensors[kSensorCount];
            sensors[S_SIGHT_CONF]     = per->confidence;
            sensors[S_DISTANCE]       = math::branchless_clamp(dist / ctx.sight_range, 0.0f, 1.0f);
            sensors[S_LIGHT]          = ctx.player_light;
            sensors[S_PLAYER_SPEED]   = math::branchless_clamp(ctx.player_speed / 7.0f, 0.0f, 1.0f);
            sensors[S_PLAYER_CROUCH]  = ctx.player_crouched ? 1.0f : 0.0f;
            sensors[S_IS_RADIO_OP]    = (st->role == static_cast<uint8_t>(Role::RadioOperator)) ? 1.0f : 0.0f;
            sensors[S_SQUAD_CASUALTY] = squad_casualty_fraction(w, st->squad);
            sensors[S_SQUAD_SIZE]     = 0.5f;
            sensors[S_VENOM_ACTIVE]   = ctx.player_venom ? 1.0f : 0.0f;
            sensors[S_HEAT]           = math::branchless_clamp(static_cast<float>(ctx.heat_tier) / 5.0f, 0.0f, 1.0f);
            sensors[S_SELF_HP]        = hp->max > 0.0f ? hp->current / hp->max : 0.0f;
            sensors[S_ALARM]          = ctx.alarm_active ? 1.0f : 0.0f;
            sensors[S_LAST_KNOWN_AGE] = saw ? 0.0f : (per->witness ? 0.8f : 0.1f);
            sensors[S_NOISE]          = heard;
            sensors[S_DISGUISE_MISS]  = (ctx.player_disguise == 0) ? 0.5f : 0.0f;
            sensors[S_IS_ATU]         = (st->role == static_cast<uint8_t>(Role::AtuElite)) ? 1.0f : 0.0f;

            const uint32_t prev_concept = sc.concept_id;
            brain.logits(sensors, sc.logits);
            if (ctx.global_steer_add && ctx.global_steer_mul) {
                // gadget-level steering (EMP jammer) is folded in through the brain
                ConceptBrain steered = brain;
                for (uint32_t c = 0; c < kConceptCount; ++c) {
                    steered.steer_add[c] = ctx.global_steer_add[c];
                    steered.steer_mul[c] = ctx.global_steer_mul[c];
                }
                sc.concept_id = steered.evaluate_steered(sc.logits, sc.steer_add, sc.steer_mul, sc.concept_acts);
            } else {
                sc.concept_id = brain.evaluate_steered(sc.logits, sc.steer_add, sc.steer_mul, sc.concept_acts);
            }

            // ---- 3b. the same sensor channels, as evidence for the Grid's belief map
            if (belief && grid_side) {
                const BeliefTuning& bt = belief->tuning();
                const float wgt = adt * 60.0f;                 // share of a Grid tick this agent's clock covered
                if (saw) {
                    belief->observe(ctx.player_pos.x, ctx.player_pos.z,
                                    bt.lr_sight * math::branchless_clamp(sight_conf, 0.0f, 1.0f), EvidenceTier::Empirical, wgt);
                }
                if (heard > 0.02f) {
                    const float loud = math::branchless_clamp(sensors[S_NOISE], 0.0f, 1.0f);
                    const bool gunshot = ctx.noise_strength >= ctx.gunshot_alert_loudness;
                    belief->observe(ctx.noise_pos.x, ctx.noise_pos.z, (gunshot ? bt.lr_gunshot : bt.lr_noise) * loud,
                                    gunshot ? EvidenceTier::Empirical : EvidenceTier::Pseudo, wgt);
                }
                if (!per->contact) belief->observe(pos.x, pos.z, bt.lr_clear, EvidenceTier::Empirical, wgt);
                // a witness relays what it saw once, when C_WITNESS_REPORT takes over
                if (sc.concept_id == C_WITNESS_REPORT && prev_concept != C_WITNESS_REPORT && per->witness) {
                    belief->observe(per->last_known_pos[0], per->last_known_pos[2], bt.lr_report, EvidenceTier::Anecdotal);
                }
            }

            // ---- 4. squad radio window ------------------------------------
            const bool is_radio_op = (st->role == static_cast<uint8_t>(Role::RadioOperator));
            bool just_started = false;
            if (per->state == aistate::Alert && is_radio_op && !ctx.alarm_active && per->radio_timer_ticks <= 0 &&
                calls_live == 0) {
                per->radio_timer_ticks = 90;      // 1.50 s @ 60 Hz, exactly 90 sim ticks
                just_started = true;
                ++calls_live;
            }
            if (per->radio_timer_ticks > 0) {
                if (per->state != aistate::Alert && per->state != aistate::Detection) {
                    per->radio_timer_ticks = 0;   // lost the target: abort quietly
                } else if (per->radio_timer_ticks == 90 && just_started) {
                    // the call starts counting down on the NEXT tick, so the
                    // window is exactly 90 simulation ticks end to end
                } else {
                    --per->radio_timer_ticks;
                    if (per->radio_timer_ticks == 0) {
                        ++out.radio_completions;
                        per->witness = 1;
                    }
                }
            }
            // bosses answer to Winters, not to the Grid's evidence ladder
            if (per->state == aistate::Alert && st->wave == 0 && saw && grid_side && !is_boss(st->role)) ++out.agents_alerted;

            // cooldowns run on the agent's time group: in Venom the Grid fires
            // and throws five times slower, exactly like everything else it does
            st->fire_cd = std::max<int32_t>(0, st->fire_cd - static_cast<int32_t>(steps));
            st->gadget_cd = std::max<int32_t>(0, st->gadget_cd - static_cast<int32_t>(steps));

            // ---- 4b. return fire: only from the concepts that mean "engage" --
            const bool unarmed = st->role == static_cast<uint8_t>(Role::Phantom) ||
                                 st->role == static_cast<uint8_t>(Role::Winters) || (hp->flags & kFlagHoldFire);
            if (!unarmed && per->state == aistate::Alert && st->fire_cd <= 0 && ctx.player_alive &&
                wants_to_engage(sc.concept_id) && out.fire_count < kMaxFireRequests) {
                const Vec3 eye{pos.x, pos.y + 1.55f, pos.z, 0.0f};
                const Vec3 chest{ctx.player_pos.x, ctx.player_pos.y + 1.15f, ctx.player_pos.z, 0.0f};
                if (math::distance_xz(pos, ctx.player_pos) < 30.0f && !ctx.geo->line_blocked(eye, chest)) {
                    FireRequest& fr = out.fires[out.fire_count++];
                    fr.entity = e.index;
                    fr.ordinal = i;
                    fr.origin = eye;
                    fr.aim = chest;
                    // ATU and riflemen carry carbines; breachers an SMG (9 mm)
                    const bool carbine = st->is_atu || st->role == static_cast<uint8_t>(Role::Rifleman) ||
                                         st->role == static_cast<uint8_t>(Role::ThermalHunter) ||
                                         st->role == static_cast<uint8_t>(Role::Raptor) ||
                                         st->role == static_cast<uint8_t>(Role::Reaper);
                    fr.weapon = static_cast<uint8_t>(carbine ? 2 : 1);
                    fr.team = hp->team;
                    // deterministic cadence: breachers cycle faster (SMG)
                    const int32_t base = st->role == static_cast<uint8_t>(Role::Breacher)
                                             ? (ctx.fire_cooldown_ticks * 2) / 3 : ctx.fire_cooldown_ticks;
                    st->fire_cd = base +
                                  static_cast<int32_t>((e.index * 7u + static_cast<uint32_t>(ctx.tick)) %
                                                       static_cast<uint32_t>(ctx.fire_cooldown_jitter));
                }
            }

            // ---- 4c. gadgets: flashbangs, smoke, frags --------------------
            if (ctx.player_alive && st->gadget_cd <= 0 && out.gadget_count < kMaxGadgetRequests) {
                const Vec3 hand{pos.x, pos.y + 1.5f, pos.z, 0.0f};
                const Vec3 lkp = ctx.sector_lkp;
                const float d_lkp = math::distance_xz(pos, lkp);
                if (st->role == static_cast<uint8_t>(Role::Breacher) && per->state == aistate::Alert &&
                    dist > 3.5f && dist < 14.0f) {
                    // QRF breach team: a flashbang ahead of every push
                    out.gadgets[out.gadget_count++] = {e.index, GadgetKind::Flashbang, hand, ctx.player_pos};
                    st->gadget_cd = ctx.flash_cooldown_ticks;
                } else if (thermal && per->state == aistate::Alert && dist < 22.0f) {
                    // thermal hunters blind everyone else and hunt inside the smoke
                    const Vec3 mid{pos.x + (ctx.player_pos.x - pos.x) * 0.45f, 0.0f,
                                   pos.z + (ctx.player_pos.z - pos.z) * 0.45f, 0.0f};
                    out.gadgets[out.gadget_count++] = {e.index, GadgetKind::Smoke, hand, mid};
                    st->gadget_cd = 1500;
                } else if (!is_atu && per->state == aistate::Alert && !saw &&
                           ctx.sector_hidden_s >= ctx.frag_cover_s && d_lkp > 4.0f && d_lkp < 18.0f) {
                    // she went to ground: flush the last known position with a frag
                    out.gadgets[out.gadget_count++] = {e.index, GadgetKind::Frag, hand, lkp};
                    st->gadget_cd = 900;
                }
            }

            // ---- 5. behaviour selection from the winning concept ----------
            navigate_and_move(w, *ctx.geo, *ctx.nav, ctx, sc, e, pos, *reinterpret_cast<Vec3*>(vel.data[i].vel),
                              per, st, out, adt, saw);
        }
        return out;
    }

    // The four concepts that are allowed to shoot back (dossier M2 §1).
    [[nodiscard]] static bool wants_to_engage(uint32_t concept_id) noexcept {
        return concept_id == C_SUPPRESS || concept_id == C_FLANK_LEFT ||
               concept_id == C_FLANK_RIGHT || concept_id == C_VENOM_POP;
    }

private:
    static void out_acts_steered(const ConceptBrain& brain, const float* sensors,
                                 const float* steer_add, const float* steer_mul,
                                 float* out, uint32_t& best_idx) noexcept {
        float best_val = -1.0f;
        best_idx = C_PATROL;
        for (uint32_t c = 0; c < kConceptCount; ++c) {
            float acc = 0.0f;
            for (uint32_t s = 0; s < kSensorCount; ++s) acc += sensors[s] * brain.w[c][s];
            acc += brain.b[c];
            acc = (acc + steer_add[c] + brain.steer_add[c]) * steer_mul[c] * brain.steer_mul[c];
            const float act = acc > 0.0f ? acc : 0.0f;
            out[c] = act;
            const uint32_t gt = math::mask_from_bool(act > best_val);
            best_val = math::branchless_select_f32(gt, act, best_val);
            best_idx = math::branchless_select_u32(gt, c, best_idx);
        }
    }

    // Five-sample visibility (head, chest, both shoulders, feet) against the
    // collision world. Returns 0..1.
    static float sample_visibility(const world::GeometryWorld& geo, Vec3 agent_pos, Vec3 player_pos,
                                   float dist) noexcept {
        const Vec3 eye{agent_pos.x, agent_pos.y + 1.62f, agent_pos.z, 0.0f};
        const float offsets[5][3] = {
            {0.0f, 1.68f, 0.0f},   // head
            {0.0f, 1.20f, 0.0f},   // chest
            {0.22f, 1.35f, 0.0f},  // right shoulder
            {-0.22f, 1.35f, 0.0f}, // left shoulder
            {0.0f, 0.25f, 0.0f}    // feet
        };
        int visible = 0;
        for (const auto& o : offsets) {
            const Vec3 target{player_pos.x + o[0], player_pos.y + o[1], player_pos.z + o[2], 0.0f};
            if (!geo.line_blocked(eye, target)) ++visible;
        }
        const float frac = static_cast<float>(visible) / 5.0f;
        // A sliver of the silhouette is not a confirmed sighting.
        if (frac < 0.4f) return 0.0f;
        return frac * (dist < 6.0f ? 1.0f : 0.85f);
    }

    // Is an undiscovered corpse inside this guard's (wide) cone, 12 m (5 m for
    // a body Kira lowered and hid), with a clear line? Marks it discovered
    // (Health.flags bit 1) so it raises the sector once, not every tick.
    static bool spot_body(ecs::World& w, const world::GeometryWorld& geo, Vec3 pos, float facing,
                          float cone_cos, Vec3& out_pos) noexcept {
        auto& hp = w.pool<ecs::Health>();
        float fs, fc;
        detmath::sincos(facing, fs, fc);
        for (uint32_t k = 0; k < hp.count; ++k) {
            ecs::Health& h = hp.data[k];
            if (h.current > 0.0f || h.team != 1 || (h.flags & 0x02u)) continue;
            const ecs::Entity be = hp.entity_at(k);
            const auto* btf = w.get<ecs::Transform>(be);
            if (!btf) continue;
            const Vec3 bp{btf->pos[0], btf->pos[1], btf->pos[2], 0.0f};
            const float d = math::distance_xz(pos, bp);
            // a body Kira lowered into shadow (flag 0x04) is only found up close
            const float reach = (h.flags & 0x04u) ? 5.0f : 12.0f;
            if (d > reach || d < 0.05f) continue;
            const float cosang = ((bp.x - pos.x) * fs + (bp.z - pos.z) * fc) / d;
            if (cosang < cone_cos) continue;
            if (geo.line_blocked({pos.x, pos.y + 1.6f, pos.z, 0.0f}, {bp.x, bp.y + 0.3f, bp.z, 0.0f})) continue;
            h.flags = static_cast<uint8_t>(h.flags | 0x02u);
            out_pos = bp;
            return true;
        }
        return false;
    }

    static float squad_casualty_fraction(ecs::World& w, uint16_t squad) noexcept {
        auto& st = w.pool<ecs::AgentState>();
        auto& hp = w.pool<ecs::Health>();
        uint32_t total = 0, dead = 0;
        for (uint32_t i = 0; i < st.count; ++i) {
            if (st.data[i].squad != squad) continue;
            ++total;
            const ecs::Entity e = st.entity_at(i);
            const ecs::Health* h = hp.get(e);
            if (h && h->current <= 0.0f) ++dead;
        }
        return total == 0 ? 0.0f : static_cast<float>(dead) / static_cast<float>(total);
    }

    static void navigate_and_move(ecs::World&, const world::GeometryWorld& geo, nav::NavGrid& navMesh,
                                  const AiContext& ctx, AgentScratch& sc, ecs::Entity e, Vec3& pos, Vec3& vel,
                                  ecs::Perception* per, ecs::AgentState* st, AiOutcome& out,
                                  float adt, bool saw) noexcept {
        // ---- choose a goal from the winning concept ------------------------
        Vec3 goal = pos;
        bool want_move = false;
        float speed = 2.1f;
        float face_override = 0.0f;
        bool has_face_override = false;

        switch (sc.concept_id) {
            case C_PATROL:
                if (sc.patrol_count > 0) {
                    goal = sc.patrol[sc.patrol_cursor % sc.patrol_count];
                    want_move = true;
                    speed = 1.9f;
                }
                break;
            case C_INVESTIGATE:
            case C_SEARCH:
            case C_DISGUISE_CHECK:
                goal = {per->last_known_pos[0], per->last_known_pos[1], per->last_known_pos[2], 0.0f};
                want_move = true;
                speed = sc.concept_id == C_DISGUISE_CHECK ? 2.2f : 2.6f;
                break;
            case C_FLANK_LEFT:
            case C_FLANK_RIGHT:
            case C_SUPPRESS:
            case C_BREACH_COVER: {
                // flank slots are perpendicular offsets around the player
                const float ang = (sc.concept_id == C_FLANK_LEFT ? 1.57f : (sc.concept_id == C_FLANK_RIGHT ? -1.57f : 0.6f));
                const float r = 7.0f + static_cast<float>((st->squad % 3)) * 2.0f;
                float sa, ca;
                detmath::sincos(ang, sa, ca);
                goal = {ctx.player_pos.x + ca * r, ctx.player_pos.y,
                        ctx.player_pos.z + sa * r, 0.0f};
                want_move = true;
                speed = 3.1f;
                break;
            }
            case C_COVER_DIVE:
            case C_EVADE:
            case C_REGROUP: {
                const Vec3 away = math::normalize_xz(pos - ctx.player_pos);
                goal = {pos.x + away.x * 6.0f, pos.y, pos.z + away.z * 6.0f, 0.0f};
                want_move = true;
                speed = 3.4f;
                break;
            }
            case C_RADIO_CALL:
            case C_TERROR_FLINCH:
                want_move = false;                 // hold position, keep talking / frozen
                break;
            case C_VENOM_POP:
                goal = {ctx.player_pos.x, ctx.player_pos.y, ctx.player_pos.z, 0.0f};
                want_move = true;
                speed = 4.6f;                      // ATU elite running hot
                break;
            default:
                if (sc.patrol_count > 0) {
                    goal = sc.patrol[sc.patrol_cursor % sc.patrol_count];
                    want_move = true;
                    speed = 1.9f;
                }
                break;
        }

        // ---- five-phase overrides (vision) ---------------------------------
        const Vec3 stim{per->stimulus_pos[0], per->stimulus_pos[1], per->stimulus_pos[2], 0.0f};
        if (per->state == aistate::Detection && sc.concept_id != C_RADIO_CALL &&
            sc.concept_id != C_TERROR_FLINCH) {
            // halt the patrol, turn toward the stimulus, walk over to inspect it
            goal = stim;
            want_move = math::distance_xz(pos, stim) > 1.2f;
            speed = 1.6f;
            face_override = detmath::atan2(stim.x - pos.x, stim.z - pos.z);
            has_face_override = true;
        } else if (per->state == aistate::Evasion && sc.concept_id != C_TERROR_FLINCH) {
            // converge on the last known position and fan out along escape lines
            float fs, fc;
            detmath::sincos(static_cast<float>(e.index % 8u) * 0.785398f, fs, fc);
            const float r = 2.5f + static_cast<float>(e.index % 3u) * 1.75f;
            goal = {ctx.sector_lkp.x + fs * r, ctx.sector_lkp.y, ctx.sector_lkp.z + fc * r, 0.0f};
            want_move = true;
            speed = 2.6f;
        } else if (per->state == aistate::Searching && sc.concept_id == C_PATROL) {
            speed *= ctx.search_speed_mult;       // caution: patrols move 1.35x faster
        }
        if ((per->state == aistate::Alert || per->state == aistate::Detection) && saw) {
            face_override = detmath::atan2(ctx.player_pos.x - pos.x, ctx.player_pos.z - pos.z);
            has_face_override = true;              // eyes on the target while engaging
        }

        // ---- campaign bosses (WS-5) -----------------------------------------
        if (st->role == static_cast<uint8_t>(Role::Phantom) && per->state == aistate::Alert) {
            // flank: sprint for the point just behind Kira's shoulders, then the
            // CQC ambush (the simulation resolves the strike itself)
            float ys, yc;
            detmath::sincos(ctx.player_yaw, ys, yc);
            goal = {ctx.player_pos.x - ys * ctx.phantom_flank_m, ctx.player_pos.y,
                    ctx.player_pos.z - yc * ctx.phantom_flank_m, 0.0f};
            want_move = math::distance_xz(pos, goal) > 0.3f;
            speed = 2.6f * ctx.phantom_sprint_mult;
            face_override = detmath::atan2(ctx.player_pos.x - pos.x, ctx.player_pos.z - pos.z);
            has_face_override = true;
        } else if (st->role == static_cast<uint8_t>(Role::Winters) && per->state == aistate::Alert) {
            want_move = false;                     // the General holds the sanctum behind his guards
        } else if (st->role == static_cast<uint8_t>(Role::Raptor)) {
            speed *= ctx.raptor_speed_mult;        // 650 HP of plating does not sprint
        }

        // ---- facing: the vision cone turns at a finite rate ---------------
        auto turn_toward = [&](float want) {
            const float err = detmath::wrap_pi(want - per->facing);
            const float max_turn = 5.0f * adt;
            per->facing = detmath::wrap_pi(per->facing + math::branchless_clamp(err, -max_turn, max_turn));
        };

        if (!want_move) {
            vel = Vec3{0.0f, 0.0f, 0.0f, 0.0f};
            sc.stuck_seconds = 0.0f;
            if (has_face_override) turn_toward(face_override);
            return;
        }

        // ---- (re)plan ---------------------------------------------------
        // A plan can hold 64 corners, the agent keeps the first 16 (writing
        // past path[] used to corrupt path_count). A cut path's last corner
        // is not the goal, so it must not read as "the goal moved" (that
        // re-planned on every tick): it is re-planned on the 30-tick timer or
        // at its end. A route that fits keeps the goal-moved test.
        constexpr uint32_t kKeep = static_cast<uint32_t>(sizeof sc.path / sizeof sc.path[0]);
        const float goal_moved = (sc.path_count && !sc.path_cut)
                                     ? math::distance_xz(goal, sc.path[sc.path_count - 1]) : 0.0f;
        const bool need_path = (sc.path_count == 0 || sc.path_cursor >= sc.path_count ||
                                goal_moved > 2.0f || ctx.tick >= sc.next_path_tick);
        if (need_path) {
            const nav::PathResult pr = navMesh.find_path(e.index, pos, goal, ctx.tick);
            ++out.path_requests;
            sc.next_path_tick = ctx.tick + 30;
            sc.path_cursor = 0;
            sc.path_cut = pr.count > kKeep ? 1u : 0u;
            sc.path_count = sc.path_cut ? kKeep : pr.count;
            for (uint32_t k = 0; k < sc.path_count; ++k) sc.path[k] = pr.points[k];
        }

        // ---- follow ------------------------------------------------------
        Vec3 target = goal;
        if (sc.path_count > 0) {
            while (sc.path_cursor < sc.path_count &&
                   math::distance_xz(pos, sc.path[sc.path_cursor]) < 0.55f) {
                ++sc.path_cursor;
            }
            if (sc.path_cursor < sc.path_count) {
                target = sc.path[sc.path_cursor];
            } else {
                target = sc.path[sc.path_count - 1];
            }
        }

        Vec3 dir = math::normalize_xz(target - pos);
        if (math::length_xz(dir) < 0.01f && sc.patrol_count > 0 && sc.concept_id == C_PATROL) {
            sc.patrol_cursor = (sc.patrol_cursor + 1) % sc.patrol_count;   // reached waypoint
            sc.path_count = 0;
        }
        vel = dir * speed;
        if (math::length_xz(dir) > 0.01f) sc.facing_yaw = detmath::atan2(dir.x, dir.z);
        turn_toward(has_face_override ? face_override : sc.facing_yaw);

        // ---- move through the same swept capsule kernel as the player ------
        // Kill-squad elites in counter-Venom advance on their own 0.45x time
        // group (vision) instead of the world's 0.20x: `adt` is already that.
        const float dt = adt;
        physics::MoveParams mp;
        mp.radius = 0.38f;
        mp.height = 1.75f;
        mp.step_height = 0.42f;
        const Vec3 before = pos;
        const Vec3 delta{vel.x * dt, -0.05f * 60.0f * dt, vel.z * dt, 0.0f};
        const physics::MoveResult mr = physics::CapsuleMover::move(geo, pos, delta, mp);
        if (mr.ground.contact) pos.y = mr.ground.y;
        vel.y = 0.0f;

        // ---- stuck detection (the old demo's fatal flaw, measured) ---------
        const float moved = math::distance_xz(before, pos);
        if (moved < 0.004f) {
            sc.stuck_seconds += dt;
            if (sc.stuck_seconds > 1.0f) {
                sc.path_count = 0;      // force a fresh plan
                st->stuck_ticks += 1;
                sc.stuck_seconds = 0.0f;
                // thermal hunters and the QRF breach team go THROUGH destructible
                // walls: ask for a breaching charge on the wall in front of them
                if ((is_thermal(st->role) || st->role == static_cast<uint8_t>(Role::Breacher)) &&
                    out.breach_box == 0xFFFFFFFFu) {
                    const Vec3 eye{pos.x, pos.y + 1.0f, pos.z, 0.0f};
                    const world::Hit h = geo.raycast(eye, math::normalize_xz(target - pos), 1.6f);
                    if (h.hit && (geo.box_flags(h.box) & world::flags::Destructible)) {
                        out.breach_box = h.box;
                        out.breach_entity = e.index;
                    }
                }
            }
        } else {
            sc.stuck_seconds = 0.0f;
        }
        st->path_len = sc.path_count;
        st->target_index = sc.concept_id;
    }
};

} // namespace gridfall::ai
