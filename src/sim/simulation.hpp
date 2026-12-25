// ===========================================================================
//  sim/simulation.hpp - the deterministic 60 Hz simulation (M2)
//
//  Strict phase order per tick (dossier 7.2). Every phase reads data produced by
//  an earlier phase and writes only its own data; nothing here touches
//  presentation, wall-clock time, or a GPU counter.
//
//    0. player state, weapon slots, Venom, mount/dismount
//    1. player locomotion (on foot through the capsule kernel, or riding a vehicle)
//    2. interaction / scanning / vehicle hijack
//    3. ordnance: dual-hand firing -> projectile CCD -> trauma -> structural damage
//    4. AI perception -> concept -> squad -> nav -> locomotion -> return fire
//    5. vehicles: suspension integration + heavy cannon -> StructuralGraph
//    6. destruction solve + world consequences (same tick)
//    7. mission objective graph + 5-Act Save the Cat beats
//    8. evidence-driven heat ladder (0..6) + GRID ATU deployment
//       + the Grid's Bayesian belief map of Kira's position (observational)
//    9. telemetry trace capture
//   10. time-group advance
// ===========================================================================
#pragma once
#include "../core/save_fields.hpp"

#include <cstdint>
#include <memory>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <string>
#include <array>

#include "../core/config.hpp"
#include "../core/detmath.hpp"
#include "../core/ecs.hpp"
#include "../core/time_groups.hpp"
#include "../core/rng.hpp"
#include "../world/geometry_world.hpp"
#include "../nav/navmesh.hpp"
#include "../physics/movement.hpp"
#include "../physics/ballistics.hpp"
#include "../physics/cqc.hpp"
#include "../physics/recoil.hpp"
#include "../destruction/structural_graph.hpp"
#include "../ai/concept_brain.hpp"
#include "../ai/agent_ai.hpp"
#include "../ai/bayesian_ace_evaluator.hpp"
#include "../mission/mission_runtime.hpp"

#include "vehicles.hpp"
#include "heat.hpp"
#include "escalation.hpp"
#include "command_frame.hpp"
#include "winters_files.hpp"
#include "../audio/acoustics.hpp"
#include "console.hpp"

namespace gridfall::sim {

using math::Vec3;
using ballistics::WeaponId;

inline constexpr uint32_t kMaxTraceAgents    = 48;
inline constexpr uint32_t kMaxTraceVehicles  = 8;
inline constexpr uint32_t kMaxTraceShells    = 24;
inline constexpr uint32_t kMaxTraceCues      = 24;     // WS-6 sound cues per trace sample
inline constexpr uint32_t kMaxDynamicAgents  = 64;   // live Grid agents in one sector

// ---------------------------------------------------------------------------
//  telemetry structures (feed the offline viewer / GridEd inspector)
// ---------------------------------------------------------------------------
struct TraceAgent {
    float    x = 0.0f, z = 0.0f, y = 0.0f;
    uint8_t  state = 0;
    uint32_t concept_id = 0;
    float    suspicion = 0.0f;
    float    hp = 0.0f;
    uint8_t  role = 0;
    uint8_t  is_atu = 0;
    uint8_t  counter_venom = 0;
    uint8_t  wave = 0;                       // 0 garrison, 1..6 escalation tier
    float    facing = 0.0f;                  // vision-cone yaw
    uint8_t  cause = 0;                      // WS-4 Corpse.cause (0 = alive)
    uint8_t  lowered = 0;                    // body lowered + hidden after a ghost takedown
    uint8_t  grappled = 0;                   // locked in Kira's execution grapple
    uint8_t  team = 1;                       // WS-5: 1 GRID, 2 Delta Squad
    uint8_t  boss = 0;                       // WS-5: Boss.kind (0 = not a boss)
    uint8_t  camo = 0;                       // WS-5: PHANTOM's optical camouflage is up
    uint8_t  plates = 0;                     // live plate bitmask (RAPTOR's 0x07)
    float    logits[ai::kConceptCount]{};    // only filled on every Nth sample
};

struct TraceVehicle {
    uint8_t  type = 0;
    float    x = 0.0f, y = 0.0f, z = 0.0f;
    float    yaw = 0.0f;
    float    health = 0.0f;
    uint8_t  occupied = 0;
    uint8_t  role = 0;                       // vehicles::VehicleRole (Grid crew)
    float    spot_x = 0.0f, spot_z = 0.0f;   // searchlight spot (recon rotorcraft)
    uint8_t  lit = 0;
};

struct TraceShell {
    float   x = 0.0f, y = 0.0f, z = 0.0f;
    uint8_t weapon = 0;
    uint8_t faction = 0;
};

struct TraceSample {
    uint64_t    tick = 0;
    Vec3        player{};
    float       player_light = 0.0f;
    float       venom_meter = 0.0f;
    float       neural_debt = 0.0f;
    uint32_t    heat_tier = 0;
    float       heat_score = 0.0f;
    float       evidence[7]{};
    bool        alarm = false;
    uint32_t    radio_active = 0;
    uint32_t    destroyed_members = 0;
    uint32_t    objectives_done = 0;
    uint32_t    objectives_total = 0;
    uint32_t    active_beat = 0xFFFFFFFFu;
    uint8_t     left_weapon = 0;
    uint8_t     right_weapon = 0;
    uint32_t    mounted = 0xFFFFFFFFu;
    float       hp = 100.0f;
    float       overcharge = 0.0f;
    uint32_t    atu_count = 0;
    uint32_t    agent_count = 0;
    TraceAgent  agents[kMaxTraceAgents]{};
    uint32_t    vehicle_count = 0;
    TraceVehicle vehicles[kMaxTraceVehicles]{};
    uint32_t    shell_count = 0;
    TraceShell  shells[kMaxTraceShells]{};
    bool        logits_valid = false;
    uint32_t    destroyed_box_count = 0;
    uint32_t    destroyed_boxes[16]{};
    // --- WS-3: threat matrix, escalation ordnance, custody -----------------
    uint8_t     phase = 0x01;                // sector aistate
    float       alert_timer = 0.0f;
    float       evasion_timer = 0.0f;
    float       flash = 0.0f;                // flashbang blindness on Kira 0..1
    int32_t     custody_ticks = 0;
    uint32_t    wave_mask = 0;
    uint32_t    throw_count = 0;
    float       throws[8][4]{};              // x, y, z, kind
    uint32_t    smoke_count = 0;
    float       smokes[4][4]{};              // x, z, radius, 0
    uint32_t    strike_count = 0;
    float       strikes[4][4]{};             // x, z, radius, fuse ticks
    // --- WS-4: recoil springs, CQC grapple, Venom surge -------------------
    float       recoil_pitch = 0.0f;         // rad, added to aim
    float       recoil_yaw = 0.0f;
    float       recoil_fov = 0.0f;           // deg of FOV punch
    float       recoil_kick = 0.0f;          // m of viewmodel kickback
    uint8_t     grapple_mode = 0;            // cqc::Mode
    uint8_t     grapple_hazard = 0;          // cqc::Hazard
    int32_t     grapple_ticks = 0;
    float       hp_max = 100.0f;
    int32_t     regen_lock = 0;              // ticks until passive regen may resume
    // --- WS-5: Winters Files ----------------------------------------------
    uint32_t    winters_mask = 0;            // campaign bitmask (bit N-1 = file N)
    uint32_t    intel_count = 0;
    float       intel[12][4]{};              // uncollected files: x, y, z, file id
    // --- WS-6: sound cues since the previous sample (what Kira hears) ------
    // tick, kind, x, y, z, direct_gain, lowpass_hz, rt60_s, lfe_gain, lfe_hz,
    // delay_ms, path
    uint32_t    cue_count = 0;
    uint32_t    cues_dropped = 0;
    float       cues[kMaxTraceCues][12]{};
    float       duck_gain = 1.0f;            // ambient/music bus gain (hitstop)
    // --- Grid belief map (ai/bayesian_ace_evaluator.hpp) ------------------
    uint32_t    belief_updates = 0;
    uint32_t    belief_suspect = 0;          // cells >= P 0.80 (patrol)
    uint32_t    belief_locked = 0;           // cells >= P 0.95 (ATU lock)
    float       belief_kira = 0.0f;          // log-odds of the cell Kira stands in
    uint32_t    belief_top_count = 0;
    float       belief_top[ai::kBeliefTop][3]{};   // x, z, log-odds - strongest leads first
};

struct TraceEvent {
    uint64_t tick = 0;
    char     kind[24]{};
    char     text[96]{};
};

struct SimStats {
    uint64_t ticks = 0;
    uint32_t path_requests = 0;
    uint32_t nav_cells_rebuilt = 0;
    uint32_t nav_invalidations = 0;
    uint32_t light_probe_invalidations = 0;
    uint32_t acoustic_portals_opened = 0;
    uint32_t sound_cues = 0;                 // WS-6: sounds emitted and evaluated
    uint32_t hitstop_ducks = 0;
    uint32_t cover_pieces_created = 0;
    uint32_t evidence_created = 0;
    uint32_t radio_interrupts = 0;
    uint32_t alarms_raised = 0;
    uint32_t shots_fired = 0;
    uint32_t pellets_fired = 0;
    uint32_t agents_killed = 0;
    // --- M2 ---
    uint32_t trauma_events = 0;
    uint32_t severed_events = 0;
    uint32_t arterial_events = 0;
    uint32_t terror_spikes = 0;
    uint32_t plate_breaks = 0;
    uint32_t player_plate_breaks = 0;
    uint32_t agent_shots = 0;
    uint32_t player_damage_ticks = 0;
    float    player_damage_j = 0.0f;
    uint32_t blasts = 0;
    uint32_t vehicle_shells = 0;
    uint32_t vehicle_hijacks = 0;
    uint32_t atu_spawned = 0;
    uint32_t counter_venom_ticks = 0;
    uint32_t beats_fired = 0;
    // WS-3
    uint32_t waves_deployed = 0;
    uint32_t sniper_shots = 0;
    uint32_t autocannon_rounds = 0;
    uint32_t flashbangs = 0;
    uint32_t frags = 0;
    uint32_t smokes = 0;
    uint32_t bombard_impacts = 0;
    uint32_t wall_breaches = 0;
    uint32_t friendly_fire_kills = 0;
    uint32_t grid_units_killed = 0;
    uint32_t bodies_found = 0;
    uint32_t gunshot_alerts = 0;
    uint32_t phase_changes = 0;
    uint32_t custody_events = 0;
    uint32_t checkpoints = 0;
    uint32_t checkpoint_restores = 0;
    // WS-4
    uint32_t cqc_ghost = 0;
    uint32_t cqc_executions = 0;
    uint32_t cqc_hazard_kills = 0;       // executions that used glass / column / ledge / wall
    uint32_t ragdoll_launches = 0;
    uint32_t ragdoll_impacts = 0;
    uint32_t ragdoll_props_broken = 0;
    uint32_t venom_surges = 0;
    float    hp_regenerated = 0.0f;
    // WS-5
    uint32_t intel_collected = 0;
    uint32_t entries_opened = 0;
    uint32_t phantom_ambushes = 0;
    uint32_t raptor_plates_stripped = 0;
    uint32_t raptor_deflections = 0;
    uint32_t winters_gun_hits = 0;
    uint32_t boss_counters = 0;
    uint32_t faction_shots = 0;
    uint32_t faction_kills = 0;
    uint32_t delta_spawned = 0;
    uint32_t elite_guards_spawned = 0;
    uint32_t traps_fired = 0;
    uint32_t lockdown_doors = 0;
    uint32_t hazard_blasts = 0;
};

class Simulation {
public:
    // --- configuration & world ------------------------------------------------
    bool init(const core::Config& cfg, const char* mission_path, uint64_t world_seed = 0x2B17DF00ull) {
        // The armoury / vehicle / heat-ladder constants live in their own data
        // file; merge it over the core tunables so one Config drives everything.
        own_cfg_ = cfg;
        (void)own_cfg_.merge("content/data/ordnance.cfg");
        const core::Config& merged = own_cfg_;
        seed_ = world_seed;
        ai_scratch_.assign(ecs::kMaxEntities, ai::AgentScratch{});
        subticks_per_tick_ = merged.u32("sim.subticks_per_tick", 1000);

        clock_.subticks_per_tick = subticks_per_tick_;
        clock_.world_num  = merged.u32("time.world_num", 1);
        clock_.world_den  = merged.u32("time.world_den", 5);
        clock_.player_num = merged.u32("time.player_num", 13);
        clock_.player_den = merged.u32("time.player_den", 20);

        move_.radius      = merged.f32("physics.capsule_radius_m", 0.38f);
        move_.height      = merged.f32("physics.capsule_height_m", 1.75f);
        move_.step_height = merged.f32("physics.step_height_m", 0.42f);
        move_.slope_limit_deg = merged.f32("physics.slope_limit_deg", 50.0f);
        move_.substeps    = merged.u32("physics.move_substeps", 4);
        gravity_          = merged.f32("physics.gravity", 22.0f);
        walk_speed_       = merged.f32("physics.max_walk_speed", 4.4f);
        sprint_speed_     = merged.f32("physics.max_sprint_speed", 7.2f);
        crouch_speed_     = merged.f32("physics.max_crouch_speed", 2.1f);

        brain_.set_identity_steering();
        brain_.load("content/data/ai_concepts.weights");

        ai_ctx_.sight_range          = merged.f32("ai.sight_range_m", 22.0f);
        ai_ctx_.hard_sight_range     = merged.f32("ai.hard_sight_range_m", 9.0f);
        ai_ctx_.hearing_radius       = merged.f32("ai.hearing_radius_m", 14.0f);
        ai_ctx_.detection_per_second = merged.f32("ai.detection_per_second", 1.35f);
        ai_ctx_.decay_per_second     = merged.f32("ai.decay_per_second", 0.35f);
        ai_ctx_.alert_suspicion      = merged.f32("ai.alert_suspicion", 1.0f);
        ai_ctx_.fire_cooldown_ticks  = merged.i32("ai.fire_cooldown_ticks", 70);
        ai_ctx_.fire_cooldown_jitter = std::max<int32_t>(1, merged.i32("ai.fire_cooldown_jitter", 26));

        player_hp_per_j_  = merged.f32("damage.player_hp_per_joule", 0.042f);
        agent_hp_per_j_   = merged.f32("damage.agent_hp_per_joule", 0.042f);
        agent_spread_rad_ = merged.f32("ai.fire_spread_deg", 3.5f) * 0.01745329252f;
        agent_accuracy_   = merged.f32("ai.accuracy", 0.18f);
        agent_wild_arc_   = merged.f32("ai.miss_arc_rad", 0.16f);

        venom_impact_     = merged.f32("venom.impact_multiplier", 1.75f);
        venom_drain_      = merged.f32("venom.drain_per_second", 0.35f);
        venom_min_trigger_ = merged.f32("venom.min_trigger", 0.20f);
        neural_debt_rate_ = merged.f32("venom.neural_debt_per_second", 0.05f);
        // vision: the injection surges Kira to 200/200; passive regen is locked
        // out while Venom runs and for 8 s after it ends
        venom_surge_hp_   = merged.f32("venom.surge_hp", 200.0f);
        base_hp_max_      = merged.f32("player.hp_max", 100.0f);
        regen_hp_per_s_   = merged.f32("player.regen_hp_per_s", 6.0f);
        regen_delay_ticks_ = static_cast<int32_t>(merged.f32("player.regen_delay_s", 5.0f) * 60.0f);
        venom_regen_lock_ticks_ = static_cast<int32_t>(merged.f32("venom.regen_lockout_s", 8.0f) * 60.0f);
        cqc_ = cqc::Tuning::from_config(merged);
        cqc_exec_loudness_ = merged.f32("cqc.execution_loudness", 0.45f);
        recoil_tune_ = recoil::Tuning::from_config(merged);
        boss_ = BossTuning::from_config(merged);
        ai_ctx_.phantom_sprint_mult = merged.f32("boss.phantom_sprint_mult", 1.6f);
        ai_ctx_.phantom_flank_m = merged.f32("boss.phantom_flank_m", 1.1f);
        ai_ctx_.raptor_speed_mult = merged.f32("boss.raptor_speed_mult", 0.85f);
        ragdoll_mult_      = merged.f32("ragdoll.impulse_multiplier", 30.0f);
        ragdoll_mass_      = merged.f32("ragdoll.body_mass_kg", 80.0f);
        ragdoll_max_mps_   = merged.f32("ragdoll.max_speed_mps", 14.0f);
        ragdoll_min_mps_   = merged.f32("ragdoll.min_launch_mps", 2.5f);
        ragdoll_venom_mul_ = merged.f32("ragdoll.venom_impulse_mult", 2.5f);
        ragdoll_lift_      = merged.f32("ragdoll.lift", 0.22f);
        ragdoll_friction_  = merged.f32("ragdoll.ground_friction_mps2", 14.0f);
        ragdoll_struct_k_  = merged.f32("ragdoll.structural_transfer", 0.1f);
        ragdoll_blast_ns_  = merged.f32("ragdoll.blast_impulse_ns", 20.0f);

        // --- M2: armoury, ordnance, vehicles, evidence ladder ----------------
        weapons_.load(merged);
        trauma_.shear_limb_j    = merged.f32("bone.limb_j", 420.0f);
        trauma_.shear_cranium_j = merged.f32("bone.cranium_j", 550.0f);
        trauma_.shear_torso_j   = merged.f32("bone.torso_j", 1800.0f);
        trauma_.plate_head_j    = merged.f32("armor.plate_head_j", 420.0f);
        trauma_.plate_torso_j   = merged.f32("armor.plate_j", 260.0f);
        trauma_.plate_limb_j    = merged.f32("armor.plate_limb_j", 140.0f);
        trauma_.blast_scale     = merged.f32("blast.damage_scale", 0.85f);
        material_cost_[0] = merged.f32("mat.glass_j", 20.0f);
        material_cost_[1] = merged.f32("mat.drywall_j", 80.0f);
        material_cost_[2] = merged.f32("mat.concrete_j", 350.0f);
        material_cost_[3] = merged.f32("mat.steel_j", 1200.0f);
        material_cost_[4] = merged.f32("mat.bedrock_j", 1.0e9f);

        veh_table_.load(merged);
        heat_.init(heat::HeatWeights::from_config(merged));
        esc_ = escalation::Tuning::from_config(merged);
        (void)charges_.load("content/data/arrest_charges.txt");   // optional: no file = no counts listed
        (void)files_.load("content/data/winters_files.cfg");       // optional: no file = lore-less pickups
        ai_ctx_.cone_normal_cos = detmath::cos(merged.f32("ai.cone_normal_deg", 70.0f) * 0.5f * 0.01745329252f);
        ai_ctx_.cone_search_cos = detmath::cos(merged.f32("ai.cone_search_deg", 110.0f) * 0.5f * 0.01745329252f);
        ai_ctx_.range_search = merged.f32("ai.range_search_m", 40.0f);
        ai_ctx_.search_speed_mult = merged.f32("ai.search_speed_mult", 1.35f);
        ai_ctx_.gunshot_alert_loudness = merged.f32("ai.gunshot_alert_loudness", 0.6f);
        ai_ctx_.flash_cooldown_ticks = esc_.flash_cooldown_ticks;
        ai_ctx_.frag_cover_s = esc_.frag_cover_s;

        if (!mission_.load(mission_path)) return false;

        if (!mission_.world().present) {
            std::fprintf(stderr, "[sim] mission %s has no world section (GMB v3 required)\n", mission_path);
            return false;
        }
        build_world();
        projectiles_.clear();
        vehicles_.clear();
        spawn_vehicles();
        markers_ = escalation::Markers{};
        for (const auto& v : mission_.volumes()) {
            const Vec3 c{v.cx, v.cy, v.cz, 0.0f};
            if (v.id.rfind("portal_", 0) == 0) markers_.portals.push_back(c);
            else if (v.id.rfind("roadblock_", 0) == 0) markers_.roadblocks.push_back(c);
            else if (v.id.rfind("lz_", 0) == 0) markers_.lz.push_back(c);
        }
        threat_ = escalation::SectorThreat{};
        director_ = escalation::Director{};
        throwables_ = escalation::Throwables{};
        strikes_ = escalation::Strikes{};
        smoke_ = ai::SmokeField{};
        // the mission start is the first canonical stealth checkpoint
        take_checkpoint();
        return true;
    }

    // --- one fixed simulation tick -------------------------------------------
    void tick(const CommandFrame& raw_cmd) {
        const uint64_t t = clock_.tick;
        cues_.clear();
        CommandFrame cmd = raw_cmd.sanitized();
        cmd.aim_yaw = detmath::wrap_pi(cmd.aim_yaw);

        // whole TG_WORLD / kill-squad ticks this step covers (cooldowns, fuses)
        {
            time::TimeGroups probe = clock_;
            (void)probe.advance(subticks_per_tick_);
            world_steps_ = static_cast<uint32_t>(probe.world_subticks / subticks_per_tick_ -
                                                 clock_.world_subticks / subticks_per_tick_);
            world_subtick_delta_ = static_cast<uint32_t>(probe.world_subticks - clock_.world_subticks);
            const uint32_t en = clock_.venom_active_mask ? esc_.t6_time_num : 1u;
            const uint32_t ed = clock_.venom_active_mask ? esc_.t6_time_den : 1u;
            elite_sub_num_ += static_cast<uint64_t>(subticks_per_tick_) * en;
            const uint64_t before = elite_subticks_;
            elite_subticks_ += elite_sub_num_ / ed;
            elite_sub_num_ %= ed;
            elite_steps_ = static_cast<uint32_t>(elite_subticks_ / subticks_per_tick_ - before / subticks_per_tick_);
        }

        // ---- EXTRADITED / CUSTODY LOCK: the arrest telemetry holds the frame,
        //      then the world resets to the last canonical stealth checkpoint
        if (custody_ticks_ > 0) {
            if (--custody_ticks_ == 0) {
                restore_checkpoint();
            } else {
                record_trace(t);
                clock_.advance(subticks_per_tick_);
                ++stats_.ticks;
                return;
            }
        }

        // ---- 0. player state / weapons / venom / mount -----------------------
        update_player_state(cmd);

        auto* ptf = world_.get<ecs::Transform>(player_);
        auto* pst = world_.get<ecs::PlayerState>(player_);
        auto* php = world_.get<ecs::Health>(player_);
        player_pos_ = Vec3{ptf->pos[0], ptf->pos[1], ptf->pos[2], 0.0f};

        // ---- 2. interaction: vehicle hijack / dismount / scanning -----------
        if (cmd.mount) handle_mount_command();
        handle_scan_command();

        // ---- 1. locomotion ---------------------------------------------------
        ai_ctx_.player_speed = 0.0f;
        if (php->current > 0.0f && !grapple_.active()) {
            if (player_vehicle_ != vehicles::kNoVehicle) {
                drive_player_vehicle(cmd);
            } else {
                move_player_on_foot(cmd);
            }
        }
        player_light_ = geo_.light_level(player_pos_);
        step_intel();
        interact_now_ = cmd.interact != 0;

        // ---- 3. ordnance ------------------------------------------------------
        noise_strength_ = 0.0f;
        fire_from_hands(cmd);
        // springs advance after the trigger, so the offset a command reads at
        // the start of the next tick is exactly the one its round will use
        recoil::step(recoil_, recoil_tune_, (1.0f / 60.0f) * clock_.player_scale());
        step_projectiles(t);
        step_grapple();          // 3b. CQC execution lock (WS-4)
        step_corpses();          // 3c. ragdoll root motion + prop impacts (WS-4)
        if (weapon_cooldown_ > 0) --weapon_cooldown_;

        // ---- 4. AI -----------------------------------------------------------
        ai_ctx_.geo             = &geo_;
        ai_ctx_.nav             = &nav_;
        ai_ctx_.player_pos      = player_pos_;
        ai_ctx_.player_yaw      = cmd.aim_yaw;
        ai_ctx_.player_light    = player_light_;
        ai_ctx_.player_speed    = player_speed_;
        ai_ctx_.player_crouched = cmd.crouch != 0;
        ai_ctx_.player_alive    = php->current > 0.0f;
        ai_ctx_.player_venom    = clock_.venom_active_mask != 0;
        ai_ctx_.player_disguise = pst->disguise_tier;
        ai_ctx_.heat_tier       = heat_.tier();
        ai_ctx_.alarm_active    = alarm_;
        ai_ctx_.tick            = t;
        ai_ctx_.world_dt        = (1.0f / 60.0f) * clock_.world_scale();
        ai_ctx_.player_dt       = (1.0f / 60.0f) * clock_.player_scale();
        ai_ctx_.noise_pos       = noise_pos_;
        ai_ctx_.noise_strength  = noise_strength_;
        for (uint32_t c = 0; c < ai::kConceptCount; ++c) { steer_add_[c] = 0.0f; steer_mul_[c] = 1.0f; }
        if (jammer_ticks_ > 0) {
            steer_mul_[ai::C_RADIO_CALL] = 0.0f;
            steer_mul_[ai::C_WITNESS_REPORT] = 0.0f;
            --jammer_ticks_;
        }
        ai_ctx_.global_steer_add = steer_add_;
        ai_ctx_.global_steer_mul = steer_mul_;
        ai_ctx_.smoke = &smoke_;
        ai_ctx_.sector_phase = threat_.phase;
        ai_ctx_.sector_lkp = threat_.has_lkp ? threat_.lkp : player_pos_;
        ai_ctx_.sector_hidden_s = threat_.hidden_s;
        ai_ctx_.searchlight_lit = searchlight_lit_;
        ai_ctx_.player_flash = player_flash_;
        ai_ctx_.elite_dt = (1.0f / 60.0f) * (clock_.venom_active_mask
                                                 ? static_cast<float>(esc_.t6_time_num) / static_cast<float>(esc_.t6_time_den)
                                                 : 1.0f);
        ai_ctx_.world_steps = world_steps_;
        ai_ctx_.elite_steps = elite_steps_;

        const ai::AiOutcome outcome = ai::AgentAi::update(world_, brain_, ai_ctx_, ai_scratch_.data(), 1, &belief_);
        stats_.path_requests += outcome.path_requests;
        stats_.counter_venom_ticks += outcome.counter_venom_active > 0 ? 1u : 0u;
        stats_.bodies_found += outcome.bodies_found;
        stats_.gunshot_alerts += outcome.gunshot_alerts;
        if (outcome.radio_completions > 0) raise_alarm(outcome.radio_completions);
        apply_agent_fire(outcome, t);
        step_ambient_sounds(t);  // 4. radio key-ups, rotor blades, the Venom heartbeat (WS-6)
        step_bosses();           // 4a. PHANTOM camouflage + ambush, boss alert latches (WS-5)
        step_factions(t);        // 4a. Grid <-> Delta Squad cross-fire (WS-5)
        handle_gadget_requests(outcome);
        if (outcome.bodies_found > 0) {
            heat_.add(heat::Evidence::Witness, 0.5f * static_cast<float>(outcome.bodies_found));
            log_event("body", "a guard found a body - sector to SEARCHING");
        }

        // ---- 4b. sector threat matrix (five phases, vision) ------------------
        {
            escalation::ThreatInputs in{};
            in.alarm_raised = outcome.radio_completions > 0;
            in.alarm_active = alarm_;
            in.contacts = outcome.contacts;
            in.searchlight = searchlight_lit_;
            in.bodies_found = outcome.bodies_found;
            in.player_pos = player_pos_;
            in.heat_tier = heat_.tier();
            in.dt = ai_ctx_.world_dt;
            const uint8_t before = threat_.phase;
            const escalation::ThreatResult tr = escalation::step_threat(threat_, in, esc_);
            if (tr.alarm_cleared && alarm_) {
                alarm_ = false;
                log_event("alarm", "alert_timer expired - sector alarm lifted");
            }
            if (tr.changed) {
                ++stats_.phase_changes;
                char text[64];
                std::snprintf(text, sizeof text, "sector %s -> %s", escalation::phase_name(before),
                              escalation::phase_name(threat_.phase));
                log_event("phase", text);
            }
        }

        // witness evidence: a local guard in ALERT with eyes on Kira. Escalation
        // units are the response itself; counting them would feed heat back
        // into more units, and a T3 firefight would run away to T6 on its own.
        for (uint32_t a = 0; a < outcome.agents_alerted; ++a) heat_.add(heat::Evidence::Witness, 0.04f);

        // ---- 5. vehicles (Grid crews first, then the integrator) -------------
        step_vehicle_crews();
        update_vehicles(cmd);

        // ---- 5b. thrown ordnance, smoke, bombardment -------------------------
        step_ordnance();

        // ---- 6. destruction solve + consequences -----------------------------
        destruction_events_.clear();
        graph_.tick(geo_, destruction_events_);
        consume_destruction_events();
        step_traps();            // 6b. lockdown doors, rigged charges, elite guards, Delta Squad (WS-5)

        // ---- 7. mission + beats ----------------------------------------------
        update_mission(t);

        // ---- 8. heat ladder + escalation waves --------------------------------
        heat_.tick();
        step_director();
        // 8a. the Grid revises its belief map once per whole TG_WORLD tick: in
        // Venom its reasoning slows with everything else (nothing reads it back)
        belief_.step(world_steps_);

        // ---- 8b. custody + stealth checkpoints -------------------------------
        check_custody();
        const uint32_t done_now = mission_.done_count();
        if (done_now > checkpoint_done_ && custody_ticks_ == 0) {
            checkpoint_done_ = done_now;
            // only a GHOST objective is a canonical stealth checkpoint
            if (heat_.tier() == 0 && threat_.phase == ai::aistate::Normal && !alarm_) {
                take_checkpoint();
                log_event("checkpoint", "stealth checkpoint saved");
            }
        }

        // ---- 9. telemetry -----------------------------------------------------
        record_trace(t);

        // ---- 10. clock --------------------------------------------------------
        clock_.advance(subticks_per_tick_);
        ++stats_.ticks;
    }

    // --- accessors ------------------------------------------------------------
    [[nodiscard]] const ecs::World& world() const noexcept { return world_; }
    [[nodiscard]] const world::GeometryWorld& geometry() const noexcept { return geo_; }
    [[nodiscard]] const nav::NavGrid& navmesh() const noexcept { return nav_; }
    [[nodiscard]] const destruction::StructuralGraph& graph() const noexcept { return graph_; }
    [[nodiscard]] const mission::MissionRuntime& mission() const noexcept { return mission_; }
    [[nodiscard]] const time::TimeGroups& clock() const noexcept { return clock_; }
    [[nodiscard]] const SimStats& stats() const noexcept { return stats_; }
    [[nodiscard]] const ballistics::ProjectilePool& projectiles() const noexcept { return projectiles_; }
    [[nodiscard]] const ballistics::WeaponTable& weapons() const noexcept { return weapons_; }
    [[nodiscard]] const vehicles::VehiclePool& vehicles() const noexcept { return vehicles_; }
    [[nodiscard]] const heat::HeatLadder& heat() const noexcept { return heat_; }
    // The Grid's belief map of Kira's position. Observational: not in state_hash().
    [[nodiscard]] const ai::BeliefGrid& belief() const noexcept { return belief_; }
    [[nodiscard]] uint64_t belief_hash() const noexcept { return belief_.hash(); }
    // An unverified tip (civilian, or one of Diamond's gang decoys) that Kira is at (x, z).
    void report_tip(float x, float z) noexcept {
        belief_.observe(x, z, belief_.tuning().lr_report, ai::EvidenceTier::Anecdotal);
    }
    // Attributed evidence (witnesses, cameras, kills...) - the only way heat rises.
    void add_evidence(heat::Evidence e, float amount = 1.0f) noexcept { heat_.add(e, amount); }
    [[nodiscard]] Vec3 player_pos() const noexcept { return player_pos_; }
    [[nodiscard]] uint64_t tick_count() const noexcept { return clock_.tick; }
    [[nodiscard]] uint32_t heat_tier() const noexcept { return heat_.tier(); }
    [[nodiscard]] bool alarm() const noexcept { return alarm_; }
    [[nodiscard]] float venom_meter() const noexcept { return venom_meter_; }
    [[nodiscard]] ecs::Entity player_entity() const noexcept { return player_; }
    [[nodiscard]] WeaponId left_weapon() const noexcept { return left_weapon_; }
    [[nodiscard]] WeaponId right_weapon() const noexcept { return right_weapon_; }
    [[nodiscard]] uint32_t mounted_vehicle() const noexcept { return player_vehicle_; }
    [[nodiscard]] float player_health() const noexcept {
        const auto* hp = world_.get<ecs::Health>(player_);
        return hp ? hp->current : 0.0f;
    }
    [[nodiscard]] float player_overcharge() const noexcept {
        const auto* hp = world_.get<ecs::Health>(player_);
        return hp ? hp->overcharge : 0.0f;
    }
    [[nodiscard]] uint32_t atu_count() const noexcept {
        uint32_t n = 0;
        const auto& st = world_.pool<ecs::AgentState>();
        for (uint32_t i = 0; i < st.count; ++i) n += (st.data[i].is_atu != 0) ? 1u : 0u;
        return n;
    }
    [[nodiscard]] const ai::AgentScratch* scratch_for(ecs::Entity e) const noexcept {
        if (e.index >= ai_scratch_.size()) return nullptr;
        return &ai_scratch_[e.index];
    }
    [[nodiscard]] uint32_t scanned_count() const noexcept {
        uint32_t n = 0;
        for (uint32_t i = 0; i < graph_.count(); ++i) n += scanned_[i];
        return n;
    }
    [[nodiscard]] const ai::ConceptBrain& brain() const noexcept { return brain_; }
    [[nodiscard]] uint32_t active_beat() const noexcept { return active_beat_; }
    [[nodiscard]] const mission::MissionFacts& facts() const noexcept { return facts_; }
    // WS-3
    [[nodiscard]] const escalation::SectorThreat& threat() const noexcept { return threat_; }
    [[nodiscard]] const escalation::Director& director() const noexcept { return director_; }
    [[nodiscard]] const escalation::Throwables& throwables() const noexcept { return throwables_; }
    [[nodiscard]] const escalation::Strikes& strikes() const noexcept { return strikes_; }
    [[nodiscard]] const ai::SmokeField& smoke() const noexcept { return smoke_; }
    [[nodiscard]] const escalation::Markers& markers() const noexcept { return markers_; }
    [[nodiscard]] const escalation::ArrestReport& last_arrest() const noexcept { return last_arrest_; }
    [[nodiscard]] const escalation::ChargeSheet& charge_sheet() const noexcept { return charges_; }
    [[nodiscard]] const escalation::Tuning& escalation_tuning() const noexcept { return esc_; }
    [[nodiscard]] int32_t custody_ticks() const noexcept { return custody_ticks_; }
    [[nodiscard]] uint32_t custody_count() const noexcept { return custody_count_; }
    [[nodiscard]] uint32_t checkpoint_count() const noexcept { return checkpoint_count_; }
    [[nodiscard]] bool has_checkpoint() const noexcept { return checkpoint_ != nullptr; }
    [[nodiscard]] float player_flash() const noexcept { return player_flash_; }
    // whole TG_WORLD / kill-squad ticks the last tick covered (0.20x vs 0.45x in Venom)
    [[nodiscard]] uint32_t last_world_steps() const noexcept { return world_steps_; }
    [[nodiscard]] uint32_t last_elite_steps() const noexcept { return elite_steps_; }
    [[nodiscard]] bool searchlight_on_player() const noexcept { return searchlight_lit_; }
    [[nodiscard]] uint32_t grid_units_alive() const noexcept {
        uint32_t n = 0;
        const auto& st = world_.pool<ecs::AgentState>();
        for (uint32_t i = 0; i < st.count; ++i) {
            if (st.data[i].wave == 0) continue;
            const auto* hp = world_.get<ecs::Health>(st.entity_at(i));
            if (hp && hp->current > 0.0f) ++n;
        }
        return n;
    }

    // --- full deterministic state hash --------------------------------------
    [[nodiscard]] uint64_t state_hash() const noexcept {
        core::Hasher h;
        h.u64(clock_.tick);
        h.u64(clock_.sim_subticks);
        h.u64(clock_.world_subticks);
        h.u64(clock_.player_subticks);
        h.u64(world_.state_hash());
        h.u64(geo_.state_hash());
        h.u64(nav_.state_hash());
        h.u64(graph_.state_hash());
        h.u64(projectiles_.state_hash());
        h.u64(vehicles_.state_hash());
        h.u64(heat_.state_hash());
        h.u32(alarm_ ? 1u : 0u);
        h.u32(mission_.done_count());
        h.u32(active_beat_);
        h.f32(venom_meter_);
        h.f32(neural_debt_);
        h.f32(player_pos_.x);
        h.f32(player_pos_.y);
        h.f32(player_pos_.z);
        h.u32(static_cast<uint32_t>(left_weapon_));
        h.u32(static_cast<uint32_t>(right_weapon_));
        h.u32(player_vehicle_);
        h.u32(atu_spawn_count_);
        h.u64(threat_.hash());
        h.u64(director_.hash());
        h.u64(throwables_.hash());
        h.u64(strikes_.hash());
        for (const ai::SmokeCloud& sm : smoke_.cloud) { h.i32(sm.ticks_left); h.i32(sm.age); h.f32(sm.c.x); h.f32(sm.c.z); }
        h.i32(custody_ticks_);
        h.u32(custody_count_);
        h.u32(checkpoint_count_);
        h.u32(checkpoint_done_);
        h.f32(player_flash_);
        h.u32(searchlight_lit_ ? 1u : 0u);
        h.u64(grapple_.hash());
        h.u64(recoil_.hash());
        h.u32(winters_mask_);
        h.u32(mission_intel_);
        h.u32(static_cast<uint32_t>(trap_state_.size()));
        for (const TrapState& ts : trap_state_) { h.u32(ts.state); h.u32(static_cast<uint32_t>(ts.fuse)); }
        h.u32(sheriff_arrest_ ? 1u : 0u);
        h.i32(regen_lock_ticks_);
        h.u64(last_player_hit_tick_);
        h.u64(elite_sub_num_);
        h.u64(elite_subticks_);
        for (uint32_t i = 0; i < graph_.count(); ++i) h.u32(scanned_[i]);
        // per-agent steering state is part of the future, so it is hashed
        const auto& per = world_.pool<ecs::Perception>();
        for (uint32_t i = 0; i < per.count; ++i) {
            const ecs::Entity e = per.entity_at(i);
            if (e.index >= ai_scratch_.size()) continue;
            const ai::AgentScratch& sc = ai_scratch_[e.index];
            h.f32(sc.steer_add[ai::C_TERROR_FLINCH]);
            h.u32(sc.concept_id);
        }
        // the dev console (WS-7) is part of the future once it has been used;
        // a run that never opened it hashes exactly as before
        if (dev_.commands) {
            h.u32(dev_.commands);
            h.u32(dev_.god); h.u32(dev_.venom_inf); h.u32(dev_.noclip); h.u32(dev_.venom_pending);
            h.u32(clock_.override_num); h.u32(clock_.override_den);
            h.u32(kit_gated_ ? 1u : 0u);
        }
        return h.value();
    }

    // --- trace / tooling output ----------------------------------------------
    [[nodiscard]] const std::vector<TraceSample>& trace() const noexcept { return trace_; }
    [[nodiscard]] const std::vector<TraceEvent>& trace_events() const noexcept { return trace_events_; }

    void set_trace_enabled(bool on, uint32_t stride = 2, uint32_t logits_every = 4) noexcept {
        trace_enabled_ = on;
        trace_stride_ = stride == 0 ? 1 : stride;
        logits_every_ = logits_every == 0 ? 1 : logits_every;
    }

    void reset_trace() noexcept { trace_.clear(); trace_events_.clear(); }

    void log_event(const char* kind, const char* fmt_text) {
        TraceEvent ev{};
        ev.tick = clock_.tick;
        std::snprintf(ev.kind, sizeof ev.kind, "%s", kind);
        std::snprintf(ev.text, sizeof ev.text, "%s", fmt_text);
        trace_events_.push_back(ev);
    }

    void inspect(FILE* out) const {
        std::fprintf(out, "=== GRIDFALL M2 SIMULATION INSPECTOR ===\n");
        std::fprintf(out, "tick=%llu  seed=%llu  cfg_hash=%016llx\n",
                     static_cast<unsigned long long>(clock_.tick),
                     static_cast<unsigned long long>(seed_),
                     static_cast<unsigned long long>(own_cfg_.hash()));
        std::fprintf(out, "time groups: sim=%llu world=%llu (%.2fx) player=%llu (%.2fx) venom=%s\n",
                     static_cast<unsigned long long>(clock_.sim_subticks),
                     static_cast<unsigned long long>(clock_.world_subticks), static_cast<double>(clock_.world_scale()),
                     static_cast<unsigned long long>(clock_.player_subticks), static_cast<double>(clock_.player_scale()),
                     clock_.venom_active_mask ? "ON" : "off");
        world_.inspect(out);
        std::fprintf(out, "geometry: %u boxes, navmesh %dx%d cells (%u walkable), %u dirty tiles\n",
                     geo_.count(), nav_.cols(), nav_.rows(), nav_.walkable_count(), nav_.dirty_tile_count());
        std::fprintf(out, "structural members: %u (%u destroyed)\n", graph_.count(), graph_.destroyed_count());
        std::fprintf(out, "armoury: L2=%s  R2=%s  |  live projectiles=%u\n",
                     ballistics::WeaponTable::name(left_weapon_),
                     ballistics::WeaponTable::name(right_weapon_), projectiles_.live_count);
        std::fprintf(out, "threat: sector %s alert_timer=%.1f evasion_timer=%.1f hidden=%.1fs lkp=(%.1f, %.1f)\n",
                     escalation::phase_name(threat_.phase), static_cast<double>(threat_.alert_timer),
                     static_cast<double>(threat_.evasion_timer), static_cast<double>(threat_.hidden_s),
                     static_cast<double>(threat_.lkp.x), static_cast<double>(threat_.lkp.z));
        std::fprintf(out, "escalation: waves=0x%02x deployed=%u units=%u vehicles=%u replacements=%u custody=%u checkpoints=%u\n",
                     director_.wave_mask, director_.waves_deployed, director_.units_spawned,
                     director_.vehicles_spawned, director_.replacements, custody_count_, checkpoint_count_);
        std::fprintf(out, "heat: tier %u (%s) score=%.1f  atu=%u deployed=%d\n",
                     heat_.tier(), heat_.tier_name(), static_cast<double>(heat_.score()), atu_count(),
                     static_cast<int>(heat_.atu_deployed()));
        std::fprintf(out, "evidence:");
        for (uint32_t i = 0; i < 7; ++i) {
            std::fprintf(out, " %s=%.1f", heat::kEvidenceNames[i],
                         static_cast<double>(heat_.evidence(static_cast<heat::Evidence>(i))));
        }
        std::fprintf(out, "\n");
        std::fprintf(out, "vehicles: %u active\n", vehicles_.count);
        for (uint32_t i = 0; i < vehicles::kMaxVehicles; ++i) {
            if (!vehicles_.active[i]) continue;
            std::fprintf(out, "  [%u] %-11s pos=(%.1f,%.1f,%.1f) yaw=%.2f hp=%.0f driver=%s\n", i,
                         vehicles::kVehicleNames[vehicles_.type[i]], static_cast<double>(vehicles_.pos[i].x),
                         static_cast<double>(vehicles_.pos[i].y), static_cast<double>(vehicles_.pos[i].z),
                         static_cast<double>(vehicles_.yaw[i]), static_cast<double>(vehicles_.health[i]),
                         vehicles_.driver[i] == vehicles::kNoDriver ? "-" : "KIRA");
        }
        mission_.print(out);
        std::fprintf(out, "heat=%u alarm=%d venom=%.3f neural_debt=%.3f player_hp=%.0f overcharge=%.0f\n",
                     heat_.tier(), static_cast<int>(alarm_), static_cast<double>(venom_meter_),
                     static_cast<double>(neural_debt_), static_cast<double>(player_health()),
                     static_cast<double>(player_overcharge()));
        std::fprintf(out, "--- agents ---\n");
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            const auto* per = world_.get<ecs::Perception>(e);
            const auto* st = world_.get<ecs::AgentState>(e);
            const auto* hp = world_.get<ecs::Health>(e);
            if (!per || !st || !hp) continue;
            const auto& sc = ai_scratch_[e.index];
            std::fprintf(out, "  agent %2u squad=%u role=%u atu=%u cv=%u pos=(%6.2f,%5.2f,%6.2f) state=0x%02x "
                              "susp=%.2f radio=%d concept=%s hp=%.0f plates=%u terror=%.2f\n",
                         e.index, st->squad, st->role, st->is_atu, st->counter_venom,
                         static_cast<double>(tf.data[i].pos[0]), static_cast<double>(tf.data[i].pos[1]),
                         static_cast<double>(tf.data[i].pos[2]), per->state, static_cast<double>(per->suspicion),
                         per->radio_timer_ticks, ai::kConceptNames[sc.concept_id], static_cast<double>(hp->current),
                         hp->plates, static_cast<double>(sc.steer_add[ai::C_TERROR_FLINCH]));
        }
        std::fprintf(out, "--- stats ---\n");
        std::fprintf(out, "  paths=%u nav_rebuilt=%u invalidations=%u probes=%u portals=%u cover=%u evidence=%u\n",
                     stats_.path_requests, stats_.nav_cells_rebuilt, stats_.nav_invalidations,
                     stats_.light_probe_invalidations, stats_.acoustic_portals_opened, stats_.cover_pieces_created,
                     stats_.evidence_created);
        std::fprintf(out, "  shots=%u pellets=%u kills=%u interrupts=%u alarms=%u\n", stats_.shots_fired,
                     stats_.pellets_fired, stats_.agents_killed, stats_.radio_interrupts, stats_.alarms_raised);
        std::fprintf(out, "  trauma=%u severed=%u arterial=%u terror=%u plates=%u enemy_shots=%u\n",
                     stats_.trauma_events, stats_.severed_events, stats_.arterial_events, stats_.terror_spikes,
                     stats_.plate_breaks, stats_.agent_shots);
        std::fprintf(out, "  blasts=%u vehicle_shells=%u hijacks=%u atu_spawned=%u counter_venom_ticks=%u beats=%u\n",
                     stats_.blasts, stats_.vehicle_shells, stats_.vehicle_hijacks, stats_.atu_spawned,
                     stats_.counter_venom_ticks, stats_.beats_fired);
        std::fprintf(out, "  player_damage_j=%.1f over %u ticks\n",
                     static_cast<double>(stats_.player_damage_j), stats_.player_damage_ticks);
    }

    void teleport_player(Vec3 p) noexcept {
        auto* t = world_.get<ecs::Transform>(player_);
        player_pos_ = p;
        t->pos[0] = p.x; t->pos[1] = p.y; t->pos[2] = p.z;
        if (player_vehicle_ != vehicles::kNoVehicle) vehicles_.dismount(player_vehicle_), player_vehicle_ = vehicles::kNoVehicle;
    }

    void damage_member(uint32_t member, float joules) {
        std::vector<destruction::DestructEvent> ev;
        graph_.apply_energy(geo_, member, joules, ev);
        destruction_events_ = ev;
        consume_destruction_events();
    }

    void trigger_jammer(uint32_t ticks) noexcept { jammer_ticks_ = ticks; }
    void set_venom(bool on) noexcept { venom_meter_ = on ? 1.0f : 0.0f; }

    // --- WS-7 developer console (src/sim/console.hpp) ---------------------------
    // Applies one console line between ticks. Returns false (and changes
    // nothing) for a line the parser rejects; `reply` gets what to print.
    bool console_line(const char* line, std::string* reply = nullptr) {
        console::Command c;
        std::string err;
        if (!console::parse(line, c, &err)) { if (reply) *reply = err; return false; }
        console(c, reply);
        return true;
    }

    void console(const console::Command& c, std::string* reply = nullptr) {
        char text[160];
        auto say = [&](const char* msg) {
            if (reply) *reply = msg;
            log_event("console", msg);
        };
        auto flip = [](uint8_t& flag, int32_t want) {
            flag = want == console::kToggle ? static_cast<uint8_t>(flag ^ 1u) : static_cast<uint8_t>(want != 0);
            return flag != 0;
        };
        if (c.op == console::Op::Help || c.op == console::Op::None) {
            if (reply) *reply = console::help_text();
            return;
        }
        ++dev_.commands;
        switch (c.op) {
            case console::Op::God:
                std::snprintf(text, sizeof text, "god %s", flip(dev_.god, c.i) ? "ON - Kira takes no damage" : "off"); say(text);
                break;
            case console::Op::VenomInf:
                std::snprintf(text, sizeof text, "venom_inf %s", flip(dev_.venom_inf, c.i) ? "ON - the meter never drains" : "off"); say(text);
                break;
            case console::Op::VenomTrigger:
                dev_.venom_pending = 1;
                say("venom_trigger - Scorpion Venom injects on the next tick");
                break;
            case console::Op::SetHeat: {
                const uint32_t tier = static_cast<uint32_t>(c.i);
                heat_.force_tier(tier);
                if (tier == 0) stand_down();
                std::snprintf(text, sizeof text, "set_heat %u%s", tier, tier == 0 ? " - pursuit cleared, sector back to NORMAL" : ""); say(text);
                break;
            }
            case console::Op::SetAi: {
                const uint32_t n = force_ai_state(static_cast<uint8_t>(c.i));
                std::snprintf(text, sizeof text, "set_ai %s - %u agents", escalation::phase_name(static_cast<uint8_t>(c.i)), n); say(text);
                break;
            }
            case console::Op::SpawnVeh: {
                float sy, cy;
                detmath::sincos(ai_ctx_.player_yaw, sy, cy);
                const Vec3 at{player_pos_.x + 6.0f * sy, player_pos_.y, player_pos_.z + 6.0f * cy, 0.0f};
                const auto type = static_cast<vehicles::VehicleType>(c.i);
                const uint32_t v = vehicles_.spawn(type, at, ai_ctx_.player_yaw, 0.0f, veh_table_);
                if (v == vehicles::kNoVehicle) {
                    say("spawn_veh - the vehicle pool is full");
                } else {
                    std::snprintf(text, sizeof text, "spawn_veh %s #%u at (%.1f, %.1f, %.1f)", vehicles::kVehicleNames[c.i], v,
                                  static_cast<double>(at.x), static_cast<double>(at.y), static_cast<double>(at.z));
                    say(text);
                }
                break;
            }
            case console::Op::Demolish: {
                const uint32_t n = demolish(c.f);
                std::snprintf(text, sizeof text, "demolish %.1f m - %u members and surfaces down", static_cast<double>(c.f), n); say(text);
                break;
            }
            case console::Op::GiveAll: {
                kit_gated_ = false;
                if (auto* pst = world_.get<ecs::PlayerState>(player_)) pst->disguise_tier = 2;
                say("give_all - every weapon unlocked (rounds are unlimited in the sim), IFF clearance tier 2");
                break;
            }
            case console::Op::Noclip:
                std::snprintf(text, sizeof text, "noclip %s", flip(dev_.noclip, c.i) ? "ON" : "off"); say(text);
                break;
            case console::Op::Tip:
                report_tip(c.f, c.g);
                std::snprintf(text, sizeof text,
                              "tip (%.1f, %.1f) - anecdotal report, trust 0.10: %+.3f log-odds there at the next Grid tick",
                              static_cast<double>(c.f), static_cast<double>(c.g),
                              static_cast<double>(ai::evidence_tier::ALPHA_ANECDOTAL * belief_.tuning().lr_report));
                say(text);
                break;
            case console::Op::Timescale:
                if (c.i == 1000) { clock_.override_num = 0; clock_.override_den = 0; }
                else { clock_.override_num = static_cast<uint32_t>(c.i); clock_.override_den = 1000u; }
                std::snprintf(text, sizeof text, "timescale %.3f (world clock)", static_cast<double>(c.i) / 1000.0); say(text);
                break;
            default: break;
        }
    }

    [[nodiscard]] bool dev_god() const noexcept { return dev_.god != 0; }
    [[nodiscard]] bool dev_noclip() const noexcept { return dev_.noclip != 0; }
    [[nodiscard]] bool dev_venom_inf() const noexcept { return dev_.venom_inf != 0; }
    [[nodiscard]] uint32_t dev_commands() const noexcept { return dev_.commands; }
    [[nodiscard]] bool kit_gated() const noexcept { return kit_gated_; }
    [[nodiscard]] uint8_t sector_phase() const noexcept { return threat_.phase; }
    [[nodiscard]] float world_time_scale() const noexcept { return clock_.world_scale(); }

    // Test / console hooks (also used by tests and the demo script).
    void set_weapons(WeaponId left, WeaponId right) noexcept {
        left_weapon_ = left;
        right_weapon_ = right;
        auto* pst = world_.get<ecs::PlayerState>(player_);
        if (pst) { pst->left_weapon = static_cast<uint8_t>(left); pst->right_weapon = static_cast<uint8_t>(right); }
    }
    void give_player_plates(uint8_t plates, float armor_j) noexcept {
        auto* hp = world_.get<ecs::Health>(player_);
        if (hp) { hp->plates = plates; hp->armor_j = armor_j; }
    }
    void spawn_vehicle_hook(vehicles::VehicleType type, Vec3 p, float yaw) {
        (void)vehicles_.spawn(type, p, yaw, 0.0f, veh_table_);
    }
    [[nodiscard]] uint32_t nearest_mountable_vehicle(float range) const noexcept {
        return vehicles_.nearest_mountable(player_pos_, range);
    }
    bool mount_vehicle(uint32_t i) noexcept {
        if (!vehicles_.active_at(i) || vehicles_.occupied(i)) return false;
        if (!vehicles_.mount(i, player_.index)) return false;
        player_vehicle_ = i;
        // Seat Kira in the vehicle so the capsule and the hull agree.
        auto* ptf = world_.get<ecs::Transform>(player_);
        ptf->pos[0] = vehicles_.pos[i].x;
        ptf->pos[1] = vehicles_.pos[i].y;
        ptf->pos[2] = vehicles_.pos[i].z;
        log_event("vehicle", "hijacked");
        ++stats_.vehicle_hijacks;
        return true;
    }
    void dismount_vehicle() noexcept {
        if (player_vehicle_ == vehicles::kNoVehicle) return;
        vehicles_.dismount(player_vehicle_);
        auto* ptf = world_.get<ecs::Transform>(player_);
        ptf->pos[0] = vehicles_.pos[player_vehicle_].x + 1.6f;
        ptf->pos[1] = vehicles_.pos[player_vehicle_].y;
        ptf->pos[2] = vehicles_.pos[player_vehicle_].z;
        log_event("vehicle", "dismounted");
        player_vehicle_ = vehicles::kNoVehicle;
    }
    void fire_vehicle_cannon_hook(float yaw) noexcept {
        if (player_vehicle_ == vehicles::kNoVehicle) return;
        const Vec3 dir{detmath::sin(yaw), 0.0f, detmath::cos(yaw), 0.0f};
        fire_vehicle_cannon(player_vehicle_, dir);
    }
    // Fires one shot from a hand immediately (used by tests + demo scripting).
    void fire_hand_hook(bool left_hand, float yaw, float pitch) {
        fire_hand(left_hand, yaw, pitch, clock_.tick);
        step_projectiles(clock_.tick);
    }
    void force_heat(heat::Evidence e, float amount) noexcept { heat_.add(e, amount); }
    // dev console `set_heat <0-6>` / tests: pin the ladder to a tier
    void force_heat_tier(uint32_t tier) noexcept { heat_.force_tier(tier); }
    void set_player_health(float hp) noexcept {
        auto* php = world_.get<ecs::Health>(player_);
        if (php) { php->current = hp; php->overcharge = 0.0f; }
    }
    void checkpoint_now() { take_checkpoint(); }

    [[nodiscard]] Vec3 agent_pos(uint32_t ordinal) const noexcept {
        const auto& tf = world_.pool<ecs::Transform>();
        uint32_t seen = 0;
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            if (!world_.has<ecs::AgentState>(e)) continue;
            if (seen++ == ordinal) return Vec3{tf.data[i].pos[0], tf.data[i].pos[1], tf.data[i].pos[2], 0.0f};
        }
        return Vec3{};
    }
    [[nodiscard]] ecs::Entity agent_entity(uint32_t ordinal) const noexcept {
        const auto& tf = world_.pool<ecs::Transform>();
        uint32_t seen = 0;
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            if (!world_.has<ecs::AgentState>(e)) continue;
            if (seen++ == ordinal) return e;
        }
        return ecs::kNullEntity;
    }
    [[nodiscard]] uint32_t agent_count() const noexcept {
        const auto& st = world_.pool<ecs::AgentState>();
        return st.count;
    }

    // --- WS-5 bosses / traps ---------------------------------------------------
    [[nodiscard]] const ecs::Boss* boss(ecs::Entity e) const noexcept { return world_.get<ecs::Boss>(e); }
    [[nodiscard]] bool venom_active() const noexcept { return clock_.venom_active_mask != 0; }
    [[nodiscard]] uint32_t trap_count() const noexcept { return static_cast<uint32_t>(trap_state_.size()); }
    [[nodiscard]] uint8_t trap_status(uint32_t i) const noexcept { return i < trap_state_.size() ? trap_state_[i].state : 0; }
    [[nodiscard]] bool sheriff_arrest() const noexcept { return sheriff_arrest_; }

    // --- WS-6 acoustics ----------------------------------------------------------
    [[nodiscard]] const std::vector<audio::Cue>& sound_cues() const noexcept { return cues_; }
    [[nodiscard]] const audio::Acoustics& acoustics() const noexcept { return acoustics_; }
    [[nodiscard]] const audio::Hitstop& hitstop() const noexcept { return hitstop_; }
    [[nodiscard]] float ambient_duck_gain() const noexcept { return hitstop_.ambient_gain(master_subtick()); }
    [[nodiscard]] uint64_t audio_subtick() const noexcept { return master_subtick(); }
    // What Kira would hear of `kind` emitted at `src` right now.
    [[nodiscard]] audio::Result hear(Vec3 src, audio::Sound kind, float level_scale = 1.0f) const noexcept {
        return acoustics_.evaluate(geo_, src, ears(), kind, level_scale);
    }
    [[nodiscard]] bool box_active(uint32_t box) const noexcept { return box < geo_.count() && geo_.active(box); }

    // --- WS-5 campaign state ---------------------------------------------------
    // The Winters Files bitmask carried between missions. Set it before init()
    // so a gated kit and the secret entry points reflect what Kira holds.
    void set_winters_files(uint16_t mask) noexcept { winters_mask_ = mask; }
    [[nodiscard]] uint16_t winters_files() const noexcept { return winters_mask_; }
    // After a .gsav load (src/sim/save_state.hpp): the AI context's pointers
    // into this object are not saved; they are the same ones tick() sets.
    void rebind_after_load() noexcept {
        ai_ctx_.geo = &geo_;
        ai_ctx_.nav = &nav_;
        ai_ctx_.smoke = &smoke_;
        ai_ctx_.global_steer_add = steer_add_;
        ai_ctx_.global_steer_mul = steer_mul_;
    }
    [[nodiscard]] uint32_t mission_intel() const noexcept { return mission_intel_; }
    [[nodiscard]] const intel::WintersFiles& files_table() const noexcept { return files_; }
    [[nodiscard]] float venom_surge_hp() const noexcept { return venom_surge_now(); }
    [[nodiscard]] ecs::Entity named_agent(const char* name) const noexcept {
        const uint32_t sid = mission_.index_of(name);
        for (const NamedAgent& na : named_agents_) if (na.name == sid) return na.e;
        return ecs::kNullEntity;
    }
    [[nodiscard]] uint32_t named_box(const char* name) const noexcept {
        const uint32_t sid = mission_.index_of(name);
        const NamedBox* b = sid == 0xFFFFFFFFu ? nullptr : find_box(sid);
        return b ? b->box : world::kNoBox;
    }

    // --- WS-4 accessors + test / console hooks -------------------------------
    [[nodiscard]] const cqc::Grapple& grapple() const noexcept { return grapple_; }
    [[nodiscard]] const cqc::Tuning& cqc_tuning() const noexcept { return cqc_; }
    [[nodiscard]] const recoil::State& recoil_state() const noexcept { return recoil_; }
    [[nodiscard]] float recoil_pitch() const noexcept { return recoil_.pitch.x; }
    [[nodiscard]] float recoil_yaw() const noexcept { return recoil_.yaw.x; }
    [[nodiscard]] float player_health_max() const noexcept {
        const auto* hp = world_.get<ecs::Health>(player_);
        return hp ? hp->max : 0.0f;
    }
    [[nodiscard]] int32_t regen_lock_ticks() const noexcept { return regen_lock_ticks_; }
    [[nodiscard]] float agent_terror(ecs::Entity e) const noexcept {
        if (e.index >= ai_scratch_.size()) return 0.0f;
        return ai_scratch_[e.index].steer_add[ai::C_TERROR_FLINCH];
    }
    void set_agent_suspicion(ecs::Entity e, float s) noexcept {
        if (auto* per = world_.get<ecs::Perception>(e)) per->suspicion = s;
    }
    void teleport_agent(ecs::Entity e, Vec3 p) noexcept {
        if (auto* tf = world_.get<ecs::Transform>(e)) { tf->pos[0] = p.x; tf->pos[1] = p.y; tf->pos[2] = p.z; }
        ai_scratch_[e.index].last_pos = p;
    }
    void set_agent_health(ecs::Entity e, float hp) noexcept {
        if (auto* h = world_.get<ecs::Health>(e)) h->current = hp;
    }
    // Adds a collision box at runtime (tests place glass panes / props).
    uint32_t add_world_box(Vec3 mn, Vec3 mx, world::Material m, uint8_t flags) {
        const uint32_t id = geo_.add_box(mn, mx, m, flags);
        if (flags & (world::flags::Destructible | world::flags::Structural | world::flags::SoundPortal))
            acoustics_.add_portal(id);
        return id;
    }
    // Direct hit, as if a round of `w` had struck agent `e` at `point`
    // travelling along `dir` (tests drive the trauma / ragdoll path exactly).
    void hit_agent_hook(ecs::Entity e, WeaponId w, Vec3 point, Vec3 dir) {
        const ballistics::WeaponSpec& spec = weapons_.get(w);
        ballistics::HitEvent ev{};
        ev.target = 0;
        ev.point = point;
        ev.dir = dir;
        ev.speed_mps = spec.velocity_mps;
        const float mass = spec.mass_g * 0.001f;
        ev.energy_j = 0.5f * mass * spec.velocity_mps * spec.velocity_mps *
                      (clock_.venom_active_mask ? venom_impact_ : 1.0f);
        ev.weapon = static_cast<uint8_t>(w);
        ev.faction = static_cast<uint8_t>(ballistics::Faction::Player);
        ev.explosive = spec.is_explosive();
        ev.area_m = spec.area_m;
        ev.final_hit = true;
        apply_hit_to_target(e.index, ev);
    }
    [[nodiscard]] bool active_radio_call(Vec3& out_pos) const noexcept {
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            const auto* per = world_.get<ecs::Perception>(e);
            if (per && per->radio_timer_ticks > 0) {
                out_pos = {tf.data[i].pos[0], tf.data[i].pos[1], tf.data[i].pos[2], 0.0f};
                return true;
            }
        }
        return false;
    }

private:
    // ======================================================================
    //  world construction from the mission's GMB v3 world section (WS-5).
    //  Box order, member order and agent order are load order and therefore
    //  part of the deterministic state; the Rainline sector rebuilt from data
    //  hashes identically to the old hand-built greybox.
    // ======================================================================
    void build_world() {
        const mission::MissionWorld& W = mission_.world();
        geo_.clear();
        graph_ = destruction::StructuralGraph{};
        box_names_.clear();
        // starting kit; a gated (campaign) kit only hands out what the
        // Winters Files have unlocked, falling back to the 9 mm / the blade
        kit_gated_ = W.loadout_gated != 0;
        kit_left_req_ = static_cast<WeaponId>(W.kit_left);
        kit_right_req_ = static_cast<WeaponId>(W.kit_right);
        left_weapon_ = kit_weapon(kit_left_req_, WeaponId::Suppressed9mm);
        right_weapon_ = kit_weapon(kit_right_req_, WeaponId::CqcBlade);
        mission_intel_ = 0;

        // --- geometry + structural graph ----------------------------------
        for (const mission::WorldBox& b : W.boxes) {
            const auto mat = static_cast<world::Material>(b.material);
            if (b.stairs) {
                for (uint32_t i = 0; i < b.count; ++i) {
                    (void)geo_.add_box({b.x0 + static_cast<float>(i) * b.step, 0.0f, b.z_min},
                                       {b.x0 + static_cast<float>(i + 1) * b.step, b.rise * static_cast<float>(i + 1), b.z_max},
                                       mat, b.flags);
                }
                continue;
            }
            const uint32_t id = geo_.add_box({b.mn[0], b.mn[1], b.mn[2]}, {b.mx[0], b.mx[1], b.mx[2]}, mat, b.flags,
                                             b.portal_member);
            uint32_t member = world::kNoBox;
            if (b.has_member) member = graph_.add_member(geo_, id, b.member_hp, b.member_graph, b.member_capacity);
            box_names_.push_back({b.name, id, member});
        }
        for (const mission::WorldBox& b : W.boxes) {
            if (b.stairs || !b.has_member) continue;
            const NamedBox* child = find_box(b.name);
            for (const uint32_t sup : b.supported_by) {
                const NamedBox* parent = find_box(sup);
                if (child && parent) graph_.link(child->member, parent->member);
            }
        }

        // --- navmesh ---------------------------------------------------------
        nav::NavConfig ncfg;
        ncfg.cell_m       = own_cfg_.f32("nav.cell_m", 0.5f);
        ncfg.tile_m       = own_cfg_.f32("nav.tile_m", 8.0f);
        ncfg.agent_radius = own_cfg_.f32("nav.agent_radius_m", 0.45f);
        ncfg.agent_height = move_.height;
        ncfg.step_height  = move_.step_height;
        // lockdown doors stand open until their trap fires
        trap_state_.assign(W.traps.size(), TrapState{});
        sheriff_arrest_ = false;
        for (const mission::WorldTrap& t : W.traps) {
            if (t.kind != mission::TrapKind::LockdownDoor) continue;
            if (const NamedBox* nb = find_box(t.box_name)) geo_.set_active(nb->box, false);
        }
        nav_.init(W.bounds[0], W.bounds[1], W.bounds[2], W.bounds[3], ncfg);
        nav_.rasterize_all(geo_, W.nav_height);
        {
            ai::BeliefTuning bt;
            bt.cell_m     = own_cfg_.f32("belief.cell_m", bt.cell_m);
            bt.idle_alpha = own_cfg_.f32("belief.idle_alpha", bt.idle_alpha);
            bt.lr_sight   = own_cfg_.f32("belief.lr_sight", bt.lr_sight);
            bt.lr_gunshot = own_cfg_.f32("belief.lr_gunshot", bt.lr_gunshot);
            bt.lr_noise   = own_cfg_.f32("belief.lr_noise", bt.lr_noise);
            bt.lr_body    = own_cfg_.f32("belief.lr_body", bt.lr_body);
            bt.lr_report  = own_cfg_.f32("belief.lr_report", bt.lr_report);
            bt.lr_clear   = own_cfg_.f32("belief.lr_clear", bt.lr_clear);
            belief_.init(W.bounds[0], W.bounds[1], W.bounds[2], W.bounds[3], bt);
        }
        acoustics_.build(geo_);      // WS-6: every box that can open is a sound portal
        cues_.clear();
        cue_backlog_.clear();
        hitstop_ = audio::Hitstop{};
        heartbeat_cd_ = 0;

        // --- player -----------------------------------------------------------
        player_ = world_.create();
        add_transform(player_, {W.spawn[0], W.spawn[1], W.spawn[2]});
        world_.add<ecs::Velocity>(player_, {});
        ecs::Health php{};
        php.current = base_hp_max_; php.max = base_hp_max_; php.team = 0;
        php.armor_j = trauma_.plate_torso_j;
        php.plates  = static_cast<uint8_t>(ballistics::kPlateHead | ballistics::kPlateTorso |
                                           ballistics::kPlateLimb);
        world_.add<ecs::Health>(player_, php);
        ecs::PlayerState pst{};
        pst.left_weapon = static_cast<uint8_t>(left_weapon_);
        pst.right_weapon = static_cast<uint8_t>(right_weapon_);
        pst.mounted_vehicle = vehicles::kNoVehicle;
        world_.add<ecs::PlayerState>(player_, pst);

        // --- agents -----------------------------------------------------------
        named_agents_.clear();
        for (const mission::WorldAgent& s : W.agents) {
            const ecs::Entity e = world_.create();
            const world::Hit support = geo_.raycast_vertical({s.x, s.probe_y, s.z}, -1.0f, s.probe_y + 4.0f);
            add_transform(e, {s.x, support.hit ? support.point.y : 0.0f, s.z});
            world_.add<ecs::Velocity>(e, {});
            ecs::Health h{};
            h.current = s.hp; h.max = s.hp; h.team = s.team;
            h.plates = s.plates;
            h.armor_j = s.armor_j;
            world_.add<ecs::Health>(e, h);
            ecs::Perception per{};
            per.state = ai::aistate::Normal;
            per.radio_operator = (s.role == static_cast<uint8_t>(ai::Role::RadioOperator)) ? 1 : 0;
            world_.add<ecs::Perception>(e, per);
            ecs::AgentState st{};
            st.role = s.role;
            st.squad = s.squad;
            world_.add<ecs::AgentState>(e, st);
            if (ai::is_boss(s.role)) {
                ecs::Boss b{};
                b.kind = static_cast<uint8_t>(s.role - 6);   // 7 PHANTOM, 8 RAPTOR, 9 WINTERS
                b.camo = b.kind == kBossPhantom ? 1 : 0;
                world_.add<ecs::Boss>(e, b);
                if (b.camo) world_.get<ecs::Health>(e)->flags |= ai::kFlagCamo;
            }
            ai::AgentScratch& sc = ai_scratch_[e.index];
            sc.patrol[0] = {s.p0x, 0.0f, s.p0z, 0.0f};
            sc.patrol[1] = {s.p1x, 0.0f, s.p1z, 0.0f};
            sc.patrol_count = 2;
            sc.last_pos = {s.x, 0.0f, s.z, 0.0f};
            named_agents_.push_back({s.name, e});
        }

        // --- Winters Files lying in the level (already-held files are not) --
        for (const mission::WorldIntel& it : W.intel) {
            if (it.file_id < 1 || it.file_id > intel::kFileCount) continue;
            if (winters_mask_ & (1u << (it.file_id - 1))) continue;
            const ecs::Entity e = world_.create();
            add_transform(e, {it.x, it.y, it.z});
            const intel::File& f = files_.file(it.file_id);
            ecs::IntelItem item{};
            item.file_id = it.file_id;
            item.unlock_type = static_cast<uint8_t>(f.unlock);
            item.unlock_id = f.unlock_id;
            world_.add<ecs::IntelItem>(e, item);
        }
        // secret entry points the campaign already holds start open
        for (uint32_t id = 1; id <= intel::kFileCount; ++id) {
            const intel::File& f = files_.file(id);
            if (f.unlock == intel::Unlock::EntryPoint && (winters_mask_ & (1u << (id - 1)))) open_entry(f.unlock_id, false);
        }
    }

    [[nodiscard]] WeaponId kit_weapon(WeaponId want, WeaponId fallback) const noexcept {
        if (!kit_gated_ || files_.weapon_unlocked(winters_mask_, static_cast<uint8_t>(want))) return want;
        return fallback;
    }

    // Opens the mission box `entry_N` (sealed door / hatch / vent).
    void open_entry(uint8_t n, bool live) {
        char name[16];
        std::snprintf(name, sizeof name, "entry_%u", static_cast<unsigned>(n));
        const uint32_t sid = mission_.index_of(name);
        const NamedBox* b = sid == 0xFFFFFFFFu ? nullptr : find_box(sid);
        if (!b || !geo_.active(b->box)) return;
        geo_.set_active(b->box, false);
        acoustics_.add_portal(b->box);
        ++stats_.entries_opened;
        if (live) {
            destruction_events_.clear();
            destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, b->box, box_centre(geo_, b->box), 0.0f});
            consume_destruction_events();
            log_event("intel", "secret entry point unlocked");
        } else {
            nav_.rasterize_all(geo_, mission_.world().nav_height);
        }
    }

    // Walking over a Winters File collects it (phase 2, after locomotion).
    void step_intel() {
        auto& pool = world_.pool<ecs::IntelItem>();
        for (uint32_t k = 0; k < pool.count; ++k) {
            ecs::IntelItem& it = pool.data[k];
            if (it.collected) continue;
            const auto* tf = world_.get<ecs::Transform>(pool.entity_at(k));
            if (!tf) continue;
            const float dx = tf->pos[0] - player_pos_.x, dz = tf->pos[2] - player_pos_.z;
            const float dy = tf->pos[1] - player_pos_.y;
            if (dx * dx + dz * dz > 1.0f || dy > 1.6f || dy < -1.6f) continue;
            collect_intel(it);
        }
    }

    void collect_intel(ecs::IntelItem& it) {
        it.collected = 1;
        winters_mask_ = static_cast<uint16_t>(winters_mask_ | (1u << (it.file_id - 1)));
        ++mission_intel_;
        ++stats_.intel_collected;
        const intel::File& f = files_.file(it.file_id);
        char text[96];
        std::snprintf(text, sizeof text, "WINTERS FILE %02u - %s", static_cast<unsigned>(it.file_id), f.title.c_str());
        log_event("intel", text);
        switch (static_cast<intel::Unlock>(it.unlock_type)) {
            case intel::Unlock::Weapon: {
                const auto w = static_cast<WeaponId>(it.unlock_id);
                // a gated kit that asked for this weapon gets it on the spot
                if (kit_gated_ && kit_left_req_ == w) set_weapons(w, right_weapon_);
                if (kit_gated_ && kit_right_req_ == w) set_weapons(left_weapon_, w);
                log_event("intel", "weapon unlocked");
                break;
            }
            case intel::Unlock::VenomCapacity:
                log_event("intel", "Venom overcharge capacity raised");
                break;
            case intel::Unlock::EntryPoint:
                open_entry(it.unlock_id, true);
                break;
            default: break;
        }
    }

    [[nodiscard]] float venom_surge_now() const noexcept {
        return venom_surge_hp_ + files_.venom_capacity_hp() * static_cast<float>(files_.venom_capacity_files(winters_mask_));
    }

    void spawn_vehicles() {
        for (const mission::WorldVehicle& v : mission_.world().vehicles) {
            (void)vehicles_.spawn(static_cast<vehicles::VehicleType>(v.type), {v.x, v.y, v.z}, v.yaw, 0.0f, veh_table_);
        }
    }

    struct NamedBox { uint32_t name = 0; uint32_t box = world::kNoBox; uint32_t member = world::kNoBox; };
    struct NamedAgent { uint32_t name = 0; ecs::Entity e = ecs::kNullEntity; };
    [[nodiscard]] const NamedBox* find_box(uint32_t name) const noexcept {
        for (const NamedBox& b : box_names_) if (b.name == name) return &b;
        return nullptr;
    }

    void add_transform(ecs::Entity e, Vec3 p) {
        ecs::Transform t{};
        t.pos[0] = p.x; t.pos[1] = p.y; t.pos[2] = p.z;
        t.rot[3] = 1.0f;
        t.scale[0] = t.scale[1] = t.scale[2] = 1.0f;
        world_.add<ecs::Transform>(e, t);
    }

    [[nodiscard]] static Vec3 box_centre(const world::GeometryWorld& g, uint32_t box) {
        if (box == world::kNoBox || box >= g.count()) return Vec3{};
        const Vec3 a = g.box_min(box), b = g.box_max(box);
        return {(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f, (a.z + b.z) * 0.5f, 0.0f};
    }

    // ======================================================================
    //  phase 0/1: player
    // ======================================================================
    void update_player_state(const CommandFrame& cmd) {
        auto* pst = world_.get<ecs::PlayerState>(player_);
        auto* php = world_.get<ecs::Health>(player_);

        if (cmd.swap) {
            const WeaponId tmp = left_weapon_;
            left_weapon_ = right_weapon_;
            right_weapon_ = tmp;
            log_event("weapon", "hands swapped");
        }

        // Vision: V *injects* Venom, and only with more than 20 % in the
        // meter. Once it is in the blood it runs until the meter is spent; a
        // one-tick tap is a full dose, not a free 200 HP surge.
        if (dev_.venom_inf) venom_meter_ = 1.0f;              // console venom_inf
        const bool want_venom = cmd.venom != 0 || venom_forced_ || dev_.venom_pending;
        if (dev_.venom_pending && venom_meter_ <= venom_min_trigger_) venom_meter_ = venom_min_trigger_ + 0.05f;
        dev_.venom_pending = 0;
        const bool keep_venom = clock_.venom_active_mask != 0 && venom_meter_ > 0.0f;
        const bool start_venom = clock_.venom_active_mask == 0 && want_venom && venom_meter_ > venom_min_trigger_;
        if (keep_venom || start_venom) {
            if (!clock_.venom_active_mask) {
                log_event("venom", "SCORPION VENOM OVERDRIVE engaged (world 0.20x / player 0.65x)");
                // vision: the injection surges Kira to 200 / 200 HP
                if (php && php->current > 0.0f) {
                    php->max = venom_surge_now();
                    php->current = venom_surge_now();
                }
                ++stats_.venom_surges;
            }
            clock_.venom_active_mask = 0xFFFFFFFFu;
            venom_meter_ -= venom_drain_ / 60.0f;
            neural_debt_ += neural_debt_rate_ / 60.0f;
            if (venom_meter_ < 0.0f) venom_meter_ = 0.0f;
        } else {
            if (clock_.venom_active_mask) {
                log_event("venom", "venom expired - regen locked 8 s");
                if (php) {
                    php->max = base_hp_max_;
                    php->current = std::min(php->current, base_hp_max_);
                }
                regen_lock_ticks_ = venom_regen_lock_ticks_;
            }
            clock_.venom_active_mask = 0;
            venom_meter_ = math::branchless_clamp(venom_meter_ + 0.002f, 0.0f, 1.0f);
            if (php && php->overcharge > 0.0f) php->overcharge = std::max(0.0f, php->overcharge - 0.04f);
        }

        // passive regeneration: after regen_delay without a hit, never during
        // Venom or its 8 s lockout, never above the base maximum
        if (php && php->current > 0.0f) {
            if (clock_.venom_active_mask) {
                regen_lock_ticks_ = venom_regen_lock_ticks_;
            } else if (regen_lock_ticks_ > 0) {
                --regen_lock_ticks_;
            } else if (clock_.tick >= last_player_hit_tick_ + static_cast<uint64_t>(regen_delay_ticks_) &&
                       php->current < php->max) {
                const float before = php->current;
                php->current = std::min(php->max, php->current + regen_hp_per_s_ / 60.0f);
                stats_.hp_regenerated += php->current - before;
            }
        }

        if (pst) {
            pst->venom_ticks_remaining = clock_.venom_active_mask ? static_cast<int32_t>(venom_meter_ * 1000.0f) : 0;
            pst->neural_debt = neural_debt_;
            pst->heat_tier = static_cast<uint8_t>(heat_.tier());
            pst->crouched = cmd.crouch;
            pst->sprinting = cmd.sprint;
            pst->left_weapon = static_cast<uint8_t>(left_weapon_);
            pst->right_weapon = static_cast<uint8_t>(right_weapon_);
            pst->fire_cd_left = fire_cd_left_;
            pst->fire_cd_right = fire_cd_right_;
            pst->mounted_vehicle = player_vehicle_;
            pst->trauma_events = stats_.severed_events;
        }
    }

    void move_player_on_foot(const CommandFrame& cmd) {
        auto* ptf = world_.get<ecs::Transform>(player_);
        const float speed = cmd.sprint ? sprint_speed_ : (cmd.crouch ? crouch_speed_ : walk_speed_);
        const float clamped = math::branchless_clamp(std::sqrt(cmd.move_x * cmd.move_x + cmd.move_z * cmd.move_z),
                                                     0.0f, 1.0f);
        const float dt_player = (1.0f / 60.0f) * clock_.player_scale();
        if (dev_.noclip) {
            // console noclip: fly along the stick, climb with the look pitch;
            // no gravity, no collision, double speed
            const float fly = 2.0f * speed * dt_player;
            player_pos_.x += cmd.move_x * fly;
            player_pos_.z += cmd.move_z * fly;
            player_pos_.y += clamped * fly * detmath::sin(cmd.aim_pitch);
            player_speed_ = 2.0f * speed * clamped;
            ptf->pos[0] = player_pos_.x;
            ptf->pos[1] = player_pos_.y;
            ptf->pos[2] = player_pos_.z;
            return;
        }
        const Vec3 delta{cmd.move_x * speed * clamped * dt_player,
                         -gravity_ * dt_player * dt_player * 60.0f,
                         cmd.move_z * speed * clamped * dt_player, 0.0f};
        const physics::MoveResult mr = physics::CapsuleMover::move(geo_, player_pos_, delta, move_);
        if (mr.ground.contact) player_pos_.y = mr.ground.y;
        push_out_of_vehicles(player_pos_, move_.radius);
        player_speed_ = speed * clamped * (clock_.venom_active_mask ? clock_.player_scale() : 1.0f);
        ptf->pos[0] = player_pos_.x;
        ptf->pos[1] = player_pos_.y;
        ptf->pos[2] = player_pos_.z;
    }

    // Ground vehicles are solid to Kira (an SUV roadblock is a wall): push her
    // capsule out of each hull's oriented footprint. Aircraft are ignored.
    void push_out_of_vehicles(Vec3& p, float radius) const noexcept {
        for (uint32_t v = 0; v < vehicles::kMaxVehicles; ++v) {
            if (!vehicles_.active[v] || v == player_vehicle_) continue;
            const vehicles::VehicleSpec& spec = veh_table_.get(vehicles_.type_at(v));
            if (spec.hover_y > 0.0f) continue;
            if (p.y > vehicles_.pos[v].y + spec.height) continue;
            float sy, cy;
            detmath::sincos(vehicles_.yaw[v], sy, cy);
            // into hull space: forward = (sy, cy), right = (cy, -sy)
            const float dx = p.x - vehicles_.pos[v].x, dz = p.z - vehicles_.pos[v].z;
            const float lx = dx * cy - dz * sy;          // along right
            const float lz = dx * sy + dz * cy;          // along forward
            const float hx = spec.half_x + radius, hz = spec.half_z + radius;
            if (std::fabs(lx) >= hx || std::fabs(lz) >= hz) continue;
            const float px = hx - std::fabs(lx), pz = hz - std::fabs(lz);
            float nlx = lx, nlz = lz;
            if (px < pz) nlx = (lx < 0.0f ? -hx : hx);
            else         nlz = (lz < 0.0f ? -hz : hz);
            p.x = vehicles_.pos[v].x + nlx * cy + nlz * sy;
            p.z = vehicles_.pos[v].z - nlx * sy + nlz * cy;
        }
    }

    void handle_mount_command() {
        if (player_vehicle_ != vehicles::kNoVehicle) {
            dismount_vehicle();
            return;
        }
        const uint32_t v = vehicles_.nearest_mountable(player_pos_, veh_table_.mount_range());
        if (v != vehicles::kNoVehicle) mount_vehicle(v);
    }

    void handle_scan_command() {
        // scanning is the interact key; it marks weak points for the collapse
        for (uint32_t m = 0; m < graph_.count(); ++m) {
            const destruction::Member& mem = graph_.member(m);
            if (mem.state == destruction::MemberState::Destroyed) continue;
            const Vec3 c = box_centre(geo_, mem.box);
            if (math::distance_xz(c, player_pos_) < 4.5f) scanned_[m] = 1;
        }
    }

    void drive_player_vehicle(const CommandFrame& cmd) {
        auto* ptf = world_.get<ecs::Transform>(player_);
        const uint32_t v = player_vehicle_;
        player_pos_ = vehicles_.pos[v];
        ptf->pos[0] = player_pos_.x;
        ptf->pos[1] = player_pos_.y;
        ptf->pos[2] = player_pos_.z;
        player_speed_ = std::sqrt(vehicles_.vel[v].x * vehicles_.vel[v].x + vehicles_.vel[v].z * vehicles_.vel[v].z);
        if (cmd.fire) fire_vehicle_cannon(v, {detmath::sin(cmd.aim_yaw), 0.0f, detmath::cos(cmd.aim_yaw), 0.0f});
    }

    // ======================================================================
    //  phase 3: ordnance
    // ======================================================================
    void fire_from_hands(const CommandFrame& cmd) {
        if (fire_cd_left_ > 0) --fire_cd_left_;
        if (fire_cd_right_ > 0) --fire_cd_right_;
        if (player_vehicle_ != vehicles::kNoVehicle) return;
        if (world_.get<ecs::Health>(player_)->current <= 0.0f) return;
        if (grapple_.active()) return;      // both hands are on the victim
        if (cmd.fire)      fire_hand(false, cmd.aim_yaw, cmd.aim_pitch, clock_.tick);
        if (cmd.fire_left) fire_hand(true, cmd.aim_yaw, cmd.aim_pitch, clock_.tick);
    }

    void fire_hand(bool left, float yaw, float pitch, uint64_t tick) {
        const WeaponId wid = left ? left_weapon_ : right_weapon_;
        if (wid == WeaponId::None) return;
        int32_t& cd = left ? fire_cd_left_ : fire_cd_right_;
        if (cd > 0) return;
        const ballistics::WeaponSpec& spec = weapons_.get(wid);
        cd = static_cast<int32_t>(spec.cooldown_ticks);

        auto* ptf = world_.get<ecs::Transform>(player_);
        const Vec3 eye{ptf->pos[0], ptf->pos[1] + 1.55f, ptf->pos[2], 0.0f};
        // the round leaves along the aim plus whatever the recoil springs
        // have not yet pulled back (WS-4): a held trigger climbs
        yaw += recoil_.yaw.x;
        pitch = math::branchless_clamp(pitch + recoil_.pitch.x, -1.4f, 1.4f);
        float sy, cy, sp, cp;
        detmath::sincos(yaw, sy, cy);
        detmath::sincos(pitch, sp, cp);
        const Vec3 fwd{sy * cp, sp, cy * cp, 0.0f};
        const Vec3 right{cy, 0.0f, -sy, 0.0f};
        const Vec3 origin = eye + fwd * 0.45f + right * (left ? -0.16f : 0.16f);

        ++stats_.shots_fired;
        noise_pos_ = origin;
        noise_strength_ = spec.loudness;
        if (spec.loudness > 0.6f) heat_.add(heat::Evidence::LoudWeapon, 0.5f);

        // melee: contextual CQC (ghost takedown or environmental execution)
        if (spec.is_melee()) {
            cqc_strike(fwd);
            return;
        }
        {   // WS-6: the shot and, a beat later, the brass on the floor
            audio::Sound snd = audio::Sound::None;
            switch (wid) {
                case WeaponId::Suppressed9mm: snd = audio::Sound::Suppressed; break;
                case WeaponId::Carbine800:    snd = audio::Sound::Gunshot; break;
                case WeaponId::Breacher12ga:  snd = audio::Sound::Shotgun; break;
                case WeaponId::Grenade40mm:   snd = audio::Sound::Launcher; break;
                default: break;
            }
            if (snd != audio::Sound::None) emit_sound(snd, origin);
            if (snd == audio::Sound::Suppressed || snd == audio::Sound::Gunshot || snd == audio::Sound::Shotgun)
                emit_sound(audio::Sound::Casing, {ptf->pos[0] + right.x * (left ? -0.5f : 0.5f), ptf->pos[1] + 0.05f,
                                                  ptf->pos[2] + right.z * (left ? -0.5f : 0.5f), 0.0f});
        }

        core::Pcg32 rng = core::make_stream(seed_, core::RngSystem::Ballistics,
                                            tick * 2ull + (left ? 1ull : 0ull));
        const uint32_t pellets = spec.pellets == 0 ? 1u : spec.pellets;
        // a flashbang ruins her aim until it fades (x6 spread at full whiteout)
        const float flash_mul = 1.0f + 5.0f * player_flash_;
        for (uint32_t p = 0; p < pellets; ++p) {
            const float spread = spec.spread_deg * 0.0174533f * flash_mul;
            const float yaw_j = rng.next_range(-spread, spread);
            const float pitch_j = rng.next_range(-spread, spread);
            // full 3D aim: pitch (and the recoil climb added to it) is honoured; the
            // old XZ-only normalise flattened every one of Kira's rounds
            const Vec3 dir = math::normalize({fwd.x + right.x * yaw_j, fwd.y + pitch_j, fwd.z + right.z * yaw_j, 0.0f});
            const Vec3 v{dir.x * spec.velocity_mps, dir.y * spec.velocity_mps, dir.z * spec.velocity_mps, 0.0f};
            if (projectiles_.spawn(origin, v, spec, player_.index, ballistics::Faction::Player, wid) !=
                ballistics::kNoProjectile) {
                ++stats_.pellets_fired;
            }
        }
        // frame-1 snap after the round has left (WS-4 recoil)
        recoil::kick(recoil_, recoil_tune_, recoil::impulse_ns(spec.mass_g, spec.velocity_mps));
    }

    // ======================================================================
    //  WS-4: contextual CQC (physics/cqc.hpp owns the rules, this owns the
    //  side effects). Health.flags: 0x02 discovered, 0x04 lowered + hidden,
    //  0x08 locked in Kira's grapple (the AI skips a grappled agent).
    // ======================================================================
    static constexpr uint8_t kFlagDiscovered = 0x02u;
    static constexpr uint8_t kFlagLowered = 0x04u;
    static constexpr uint8_t kFlagGrappled = 0x08u;

    [[nodiscard]] ecs::Entity resolve_entity(uint32_t index) const noexcept {
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            if (tf.entity_at(i).index == index) return tf.entity_at(i);
        }
        return ecs::kNullEntity;
    }

    // The blade reaches 1.8 m from Kira, in front of her (a body pressed
    // against her counts whatever the facing). Nearest living agent wins.
    void cqc_strike(Vec3 fwd) {
        if (grapple_.active()) return;
        const float fl = std::sqrt(fwd.x * fwd.x + fwd.z * fwd.z);
        const float fx = fl > 1e-5f ? fwd.x / fl : 0.0f, fz = fl > 1e-5f ? fwd.z / fl : 1.0f;
        const auto& tf = world_.pool<ecs::Transform>();
        ecs::Entity best = ecs::kNullEntity;
        float best_d = cqc_.reach_m;
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            if (!world_.has<ecs::AgentState>(e)) continue;
            const auto* hp = world_.get<ecs::Health>(e);
            if (!hp || hp->current <= 0.0f) continue;
            const float dx = tf.data[i].pos[0] - player_pos_.x, dz = tf.data[i].pos[2] - player_pos_.z;
            const float dy = tf.data[i].pos[1] - player_pos_.y;
            if (dy > 1.0f || dy < -1.0f) continue;                // not on another floor
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d > best_d) continue;
            if (d > 0.6f && (dx * fx + dz * fz) < 0.0f) continue; // behind her
            best_d = d;
            best = e;
        }
        if (best == ecs::kNullEntity) return;

        auto* per = world_.get<ecs::Perception>(best);
        const float suspicion = per ? per->suspicion : 0.0f;
        const cqc::Mode mode = cqc::classify(suspicion, clock_.venom_active_mask != 0, cqc_);
        if (ecs::Boss* b = world_.get<ecs::Boss>(best)) {
            if (boss_cqc(best, *b, per, mode)) return;
        }
        if (ai::AgentAi::interrupt_radio(world_, best)) {
            ++stats_.radio_interrupts;
            ++radio_interrupted_;
            log_event("radio", "RADIO INTERRUPTED - CQC takedown");
        }
        if (mode == cqc::Mode::Ghost) ghost_takedown(best);
        else begin_execution(best);
    }

    // Common death bookkeeping for a CQC kill.
    void cqc_kill(ecs::Entity e) {
        auto* hp = world_.get<ecs::Health>(e);
        const auto* st = world_.get<ecs::AgentState>(e);
        hp->current = 0.0f;
        hp->flags = static_cast<uint8_t>(hp->flags & ~(kFlagGrappled | ai::kFlagCamo));
        ++stats_.agents_killed;
        if (st && st->wave != 0) ++stats_.grid_units_killed;
        log_boss_down(e);
    }

    void ghost_takedown(ecs::Entity e) {
        auto* tf = world_.get<ecs::Transform>(e);
        cqc_kill(e);
        ++stats_.cqc_ghost;
        // silent: the blade's own 0.05 signature (fire_hand already set it at
        // Kira's hand); nothing that carries past 2 m
        // only a guard inside the witness radius with a clear line saw it
        const Vec3 body{tf->pos[0], tf->pos[1], tf->pos[2], 0.0f};
        const auto& pool = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < pool.count; ++i) {
            const ecs::Entity o = pool.entity_at(i);
            if (o == e || !world_.has<ecs::AgentState>(o)) continue;
            const auto* ohp = world_.get<ecs::Health>(o);
            auto* oper = world_.get<ecs::Perception>(o);
            if (!ohp || ohp->current <= 0.0f || !oper) continue;
            const Vec3 op{pool.data[i].pos[0], pool.data[i].pos[1], pool.data[i].pos[2], 0.0f};
            if (math::distance_xz(op, body) > cqc_.witness_radius_m) continue;
            if (geo_.line_blocked({op.x, op.y + 1.6f, op.z, 0.0f}, {body.x, body.y + 1.0f, body.z, 0.0f})) continue;
            oper->suspicion = std::max(oper->suspicion, 1.0f);
            oper->witness = 1;
            oper->last_known_pos[0] = player_pos_.x;
            oper->last_known_pos[1] = player_pos_.y;
            oper->last_known_pos[2] = player_pos_.z;
        }
        // a hidden body is still a body the Grid can identify, but half the
        // evidence of one left in the open
        heat_.add(heat::Evidence::Kill, 0.5f);
        // lower it and drag it into the darkest reachable spot
        const Vec3 to = cqc::shadow_drag_target(geo_, body, cqc_);
        tf->pos[0] = to.x;
        tf->pos[2] = to.z;
        auto* hp = world_.get<ecs::Health>(e);
        hp->flags = static_cast<uint8_t>(hp->flags | kFlagLowered);
        ecs::Corpse& c = mark_corpse(e, 3, 0);
        c.lowered = 1;
        emit_sound(audio::Sound::Takedown, {to.x, body.y + 0.4f, to.z, 0.0f});
        log_event("cqc", "ghost takedown - body lowered into shadow");
    }

    void begin_execution(ecs::Entity e) {
        const auto* tf = world_.get<ecs::Transform>(e);
        auto* hp = world_.get<ecs::Health>(e);
        const Vec3 feet{tf->pos[0], tf->pos[1], tf->pos[2], 0.0f};
        const cqc::HazardHit hz = cqc::find_hazard(geo_, graph_, feet, cqc_);
        grapple_ = cqc::Grapple{};
        grapple_.mode = static_cast<uint8_t>(cqc::Mode::Execution);
        grapple_.hazard = static_cast<uint8_t>(hz.kind);
        grapple_.victim = e.index;
        grapple_.victim_gen = e.generation;
        grapple_.hazard_box = hz.box;
        grapple_.ticks_left = cqc_.grapple_ticks;
        grapple_.anchor = player_pos_;
        grapple_.hazard_point = hz.point;
        grapple_.hazard_dir = hz.dir;
        hp->flags = static_cast<uint8_t>(hp->flags | kFlagGrappled);
        char text[96];
        std::snprintf(text, sizeof text, "ENVIRONMENTAL EXECUTION - grapple locked (%s)", cqc::hazard_name(hz.kind));
        log_event("cqc", text);
    }

    void release_grapple() {
        const ecs::Entity v = resolve_entity(grapple_.victim);
        if (v != ecs::kNullEntity) {
            if (auto* hp = world_.get<ecs::Health>(v)) hp->flags = static_cast<uint8_t>(hp->flags & ~kFlagGrappled);
        }
        grapple_ = cqc::Grapple{};
    }

    void step_grapple() {
        if (!grapple_.active()) return;
        const ecs::Entity v = resolve_entity(grapple_.victim);
        auto* vhp = v != ecs::kNullEntity ? world_.get<ecs::Health>(v) : nullptr;
        auto* php = world_.get<ecs::Health>(player_);
        // the lock breaks if either of them is already dead
        if (!vhp || vhp->current <= 0.0f || !php || php->current <= 0.0f || v.generation != grapple_.victim_gen) {
            release_grapple();
            return;
        }
        // Kira holds her ground; the victim is driven into the hazard
        auto* ptf = world_.get<ecs::Transform>(player_);
        player_pos_ = grapple_.anchor;
        ptf->pos[0] = player_pos_.x; ptf->pos[1] = player_pos_.y; ptf->pos[2] = player_pos_.z;
        auto* vtf = world_.get<ecs::Transform>(v);
        if (grapple_.hazard != static_cast<uint8_t>(cqc::Hazard::None)) {
            const float dx = grapple_.hazard_point.x - vtf->pos[0], dz = grapple_.hazard_point.z - vtf->pos[2];
            const float d = std::sqrt(dx * dx + dz * dz);
            if (d > 0.35f) {
                const float step = std::min(0.04f, d - 0.35f);
                vtf->pos[0] += dx / d * step;
                vtf->pos[2] += dz / d * step;
            }
        }
        if (--grapple_.ticks_left > 0) return;
        resolve_execution(v);
    }

    void resolve_execution(ecs::Entity v) {
        auto* vtf = world_.get<ecs::Transform>(v);
        // RAPTOR's plating takes the Venom-dosed blade: the finisher shears it
        // off, he survives the lock and is a soft target from here on
        if (ecs::Boss* b = world_.get<ecs::Boss>(v); b && b->kind == kBossRaptor && !b->stripped) {
            auto* vhp = world_.get<ecs::Health>(v);
            vhp->flags = static_cast<uint8_t>(vhp->flags & ~kFlagGrappled);
            grapple_ = cqc::Grapple{};
            ++stats_.cqc_executions;
            strip_raptor(v, boss_.raptor_finisher_hp, "Venom blade finisher");
            return;
        }
        const auto hazard = static_cast<cqc::Hazard>(grapple_.hazard);
        // lethal shear: the blade goes under the plate, cranium energy above
        // bone.cranium_j by the configured margin
        const float joules = trauma_.shear_cranium_j * cqc_.shear_margin / 0.85f;
        const ballistics::TraumaResult tr = ballistics::resolve_trauma(
            joules, static_cast<uint8_t>(ballistics::BodyZone::Head), 0.0f, 0, v.index * 7u + 6u, trauma_);
        uint64_t severed = tr.severed_bone_bitmask;
        if (hazard == cqc::Hazard::Wall || hazard == cqc::Hazard::Column)
            severed |= 1ull << (ballistics::kSpineBitBase + (v.index % 8u));      // slammed: spine
        if (hazard == cqc::Hazard::Ledge)
            severed |= 1ull << (ballistics::kLowerLimbBitBase + (v.index % 8u));  // the fall
        cqc_kill(v);
        ++stats_.cqc_executions;
        ++stats_.severed_events;
        ++stats_.trauma_events;
        ++stats_.arterial_events;
        heat_.add(heat::Evidence::Kill, 1.0f);
        ecs::Corpse& c = mark_corpse(v, 4, severed);
        emit_sound(audio::Sound::Execution, {vtf->pos[0], vtf->pos[1] + 1.0f, vtf->pos[2], 0.0f});
        // the slam is heard, but it is not a gunshot
        noise_pos_ = {vtf->pos[0], vtf->pos[1] + 1.0f, vtf->pos[2], 0.0f};
        noise_strength_ = std::max(noise_strength_, cqc_exec_loudness_);

        // C_TERROR_FLINCH steer_add += 2.5 on every enemy brain within 12 m
        const auto& pool = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < pool.count; ++i) {
            const ecs::Entity o = pool.entity_at(i);
            if (o == v || !world_.has<ecs::AgentState>(o)) continue;
            const auto* ohp = world_.get<ecs::Health>(o);
            if (!ohp || ohp->current <= 0.0f) continue;
            const float dx = pool.data[i].pos[0] - vtf->pos[0], dz = pool.data[i].pos[2] - vtf->pos[2];
            if (dx * dx + dz * dz > cqc_.terror_radius_m * cqc_.terror_radius_m) continue;
            ai::AgentScratch& sc = ai_scratch_[o.index];
            if (!sc.steer_initialised) {
                for (uint32_t k = 0; k < ai::kConceptCount; ++k) { sc.steer_add[k] = 0.0f; sc.steer_mul[k] = 1.0f; }
                sc.steer_initialised = 1;
            }
            sc.steer_add[ai::C_TERROR_FLINCH] += cqc_.terror_add;
            ++stats_.terror_spikes;
        }

        // +20 HP overcharge for Kira
        if (auto* php = world_.get<ecs::Health>(player_)) php->overcharge += cqc_.overcharge;

        // the room takes the hit
        const Vec3 hit_at{grapple_.hazard_point.x, vtf->pos[1] + 1.1f, grapple_.hazard_point.z, 0.0f};
        switch (hazard) {
            case cqc::Hazard::Glass:
                if (grapple_.hazard_box != world::kNoBox && geo_.active(grapple_.hazard_box)) {
                    geo_.set_active(grapple_.hazard_box, false);
                    destruction_events_.clear();
                    destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, grapple_.hazard_box, hit_at, 0.0f});
                    destruction_events_.push_back({destruction::EventKind::EvidenceCreated, 0, grapple_.hazard_box, hit_at, 1.0f});
                    consume_destruction_events();
                    heat_.add(heat::Evidence::Destruction, 0.5f);
                }
                c.vel[0] = grapple_.hazard_dir.x * 3.0f; c.vel[1] = 0.5f; c.vel[2] = grapple_.hazard_dir.z * 3.0f;
                break;
            case cqc::Hazard::Column: {
                const uint32_t member = graph_.member_for_box(grapple_.hazard_box);
                if (member != world::kNoBox) {
                    destruction_events_.clear();
                    if (graph_.apply_energy(geo_, member, cqc_.hazard_j, destruction_events_)) {
                        log_event("collapse", "load-bearing member failed (execution slam)");
                        heat_.add(heat::Evidence::Destruction, 1.0f);
                    }
                    consume_destruction_events();
                }
                c.impacts = static_cast<uint16_t>(c.impacts + 1);
                ++stats_.ragdoll_impacts;
                break;
            }
            case cqc::Hazard::Ledge:
                c.vel[0] = grapple_.hazard_dir.x * 3.5f; c.vel[1] = 1.5f; c.vel[2] = grapple_.hazard_dir.z * 3.5f;
                break;
            case cqc::Hazard::Wall:
                c.impacts = static_cast<uint16_t>(c.impacts + 1);
                ++stats_.ragdoll_impacts;
                break;
            default: break;
        }
        if (hazard != cqc::Hazard::None) ++stats_.cqc_hazard_kills;
        c.ticks = 1;   // the execution sets its own motion; skip the launch threshold
        if (c.vel[0] != 0.0f || c.vel[2] != 0.0f) ++stats_.ragdoll_launches;
        char text[96];
        std::snprintf(text, sizeof text, "execution complete (%s) - terror wave, +%.0f overcharge",
                      cqc::hazard_name(hazard), static_cast<double>(cqc_.overcharge));
        log_event("cqc", text);
        grapple_ = cqc::Grapple{};
    }

    // ======================================================================
    //  WS-5: campaign bosses, Delta Squad (the third side) and mission traps
    // ======================================================================
    static constexpr uint8_t kBossPhantom = 1, kBossRaptor = 2, kBossWinters = 3;

    struct BossTuning {
        float   phantom_reach_m = 1.5f;
        float   phantom_strike_hp = 30.0f;
        int32_t phantom_strike_cd = 120;
        int32_t phantom_reveal_ticks = 180;
        float   phantom_venom_reveal_m = 6.0f;
        float   raptor_plated_mult = 0.1f;
        float   raptor_strip_hp = 120.0f;
        float   raptor_finisher_hp = 150.0f;
        float   raptor_debris_m = 1.5f;
        float   cqc_counter_hp = 20.0f;
        float   winters_gun_mult = 0.5f;
        float   hazard_hp_per_j = 0.02f;
        float   elite_hp = 160.0f;
        float   reaper_hp = 320.0f;
        float   delta_hp = 140.0f;
        float   faction_range_m = 22.0f;

        static BossTuning from_config(const core::Config& c) noexcept {
            BossTuning t;
            t.phantom_reach_m = c.f32("boss.phantom_reach_m", 1.5f);
            t.phantom_strike_hp = c.f32("boss.phantom_strike_hp", 30.0f);
            t.phantom_strike_cd = c.i32("boss.phantom_strike_cd_ticks", 120);
            t.phantom_reveal_ticks = c.i32("boss.phantom_reveal_ticks", 180);
            t.phantom_venom_reveal_m = c.f32("boss.phantom_venom_reveal_m", 6.0f);
            t.raptor_plated_mult = c.f32("boss.raptor_plated_damage_mult", 0.1f);
            t.raptor_strip_hp = c.f32("boss.raptor_strip_damage_hp", 120.0f);
            t.raptor_finisher_hp = c.f32("boss.raptor_finisher_hp", 150.0f);
            t.raptor_debris_m = c.f32("boss.raptor_debris_margin_m", 1.5f);
            t.cqc_counter_hp = c.f32("boss.cqc_counter_hp", 20.0f);
            t.winters_gun_mult = c.f32("boss.winters_gun_damage_mult", 0.5f);
            t.hazard_hp_per_j = c.f32("trap.hazard_hp_per_j", 0.02f);
            t.elite_hp = c.f32("trap.elite_guard_hp", 160.0f);
            t.reaper_hp = c.f32("delta.reaper_hp", 320.0f);
            t.delta_hp = c.f32("delta.operator_hp", 140.0f);
            t.faction_range_m = c.f32("delta.engage_range_m", 22.0f);
            return t;
        }
    };

    struct TrapState {
        uint8_t state = 0;      // 0 armed, 1 fuse burning, 2 fired
        int32_t fuse = 0;       // world ticks left
    };

    // Console set_heat 0: the sector stands down - alarm off, phase NORMAL,
    // every agent back to an unalerted state.
    void stand_down() {
        alarm_ = false;
        (void)force_ai_state(ai::aistate::Normal);
    }

    // Console set_ai: the sector phase and every living agent's perception
    // move to `state` together, with the timers the vision gives each phase,
    // so the threat matrix carries on from there instead of snapping back.
    uint32_t force_ai_state(uint8_t state) {
        threat_.phase = state;
        threat_.alert_timer = state == ai::aistate::Alert ? 60.0f : 0.0f;
        threat_.evasion_timer = state == ai::aistate::Evasion ? 45.0f : 0.0f;
        threat_.caution_timer = state == ai::aistate::Searching ? 60.0f : 0.0f;
        threat_.hidden_s = state == ai::aistate::Evasion ? 6.0f : 0.0f;
        const bool knows = state == ai::aistate::Detection || state == ai::aistate::Alert || state == ai::aistate::Evasion;
        threat_.lkp = player_pos_;
        threat_.has_lkp = knows ? 1 : 0;
        ++threat_.transitions;
        if (state == ai::aistate::Alert) alarm_ = true;
        if (state == ai::aistate::Normal) alarm_ = false;
        const float sus = state == ai::aistate::Normal ? 0.0f
                        : state == ai::aistate::Detection ? 0.6f
                        : state == ai::aistate::Searching ? 0.3f : 1.0f;
        uint32_t n = 0;
        auto& per = world_.pool<ecs::Perception>();
        for (uint32_t i = 0; i < per.count; ++i) {
            const ecs::Entity e = per.entity_at(i);
            const auto* hp = world_.get<ecs::Health>(e);
            if (!hp || hp->current <= 0.0f || !world_.has<ecs::AgentState>(e)) continue;
            ecs::Perception& p = per.data[i];
            p.state = state;
            p.suspicion = sus;
            p.confidence = sus;
            p.radio_timer_ticks = 0;
            if (knows) {
                p.last_known_pos[0] = player_pos_.x; p.last_known_pos[1] = player_pos_.y; p.last_known_pos[2] = player_pos_.z;
                p.stimulus_pos[0] = player_pos_.x; p.stimulus_pos[1] = player_pos_.y; p.stimulus_pos[2] = player_pos_.z;
            }
            ++n;
        }
        return n;
    }

    // Console demolish: every intact structural member whose box centre is
    // within `radius` of Kira fails now (the graph then cascades whatever it
    // was holding up), and every destructible surface in range is removed.
    uint32_t demolish(float radius) {
        uint32_t n = 0;
        const Vec3 at = player_pos_;
        destruction_events_.clear();
        for (uint32_t m = 0; m < graph_.count(); ++m) {
            const destruction::Member& mem = graph_.member(m);
            if (mem.state == destruction::MemberState::Destroyed || mem.box >= geo_.count()) continue;
            if (math::distance(box_centre(geo_, mem.box), at) > radius) continue;
            if (graph_.apply_energy(geo_, m, 1.0e12f, destruction_events_)) ++n;
        }
        for (uint32_t b = 0; b < geo_.count(); ++b) {
            if (!geo_.active(b) || !(geo_.box_flags(b) & world::flags::Destructible)) continue;
            if (graph_.member_for_box(b) != world::kNoBox) continue;     // handled above
            const Vec3 c = box_centre(geo_, b);
            if (math::distance(c, at) > radius) continue;
            geo_.set_active(b, false);
            destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, b, c, 0.0f});
            ++n;
        }
        consume_destruction_events();
        return n;
    }

    // Damage to Kira from anything that is not a round: PHANTOM's blade, a
    // boss throwing off a grapple, a rigged charge. Overcharge first.
    void damage_player(float hp_loss, const char* why) {
        auto* hp = world_.get<ecs::Health>(player_);
        if (!hp || hp->current <= 0.0f || hp_loss <= 0.0f) return;
        if (dev_.god) return;                                  // console god
        float remaining = hp_loss;
        if (hp->overcharge > 0.0f) {
            const float a = std::min(hp->overcharge, remaining);
            hp->overcharge -= a;
            remaining -= a;
        }
        hp->current = std::max(0.0f, hp->current - remaining);
        last_player_hit_tick_ = clock_.tick;
        log_event("hit", why);
        if (hp->current <= 0.0f) log_event("death", "KIRA DOWN - mission failed");
    }

    // Death bookkeeping for the campaign paths. `by_kira` decides whether it
    // is evidence against her (heat) and collateral on the mission sheet.
    void npc_killed(ecs::Entity e, uint8_t cause, bool by_kira) {
        auto* hp = world_.get<ecs::Health>(e);
        const auto* st = world_.get<ecs::AgentState>(e);
        if (!hp) return;
        hp->current = 0.0f;
        hp->flags = static_cast<uint8_t>(hp->flags & ~(kFlagGrappled | ai::kFlagCamo));
        if (by_kira) {
            ++stats_.agents_killed;
            if (st && st->wave != 0) ++stats_.grid_units_killed;
            heat_.add(heat::Evidence::Kill, 1.0f);
        } else {
            ++stats_.faction_kills;
        }
        if (ai::AgentAi::interrupt_radio(world_, e)) {
            ++stats_.radio_interrupts;
            if (by_kira) ++radio_interrupted_;
        }
        log_boss_down(e);
        mark_corpse(e, cause, 0);
    }

    void log_boss_down(ecs::Entity e) {
        if (const ecs::Boss* b = world_.get<ecs::Boss>(e)) {
            char text[64];
            std::snprintf(text, sizeof text, "%s DOWN", boss_name(b->kind));
            log_event("boss", text);
        }
    }

    [[nodiscard]] static const char* boss_name(uint8_t kind) noexcept {
        switch (kind) {
            case kBossPhantom: return "PHANTOM";
            case kBossRaptor:  return "RAPTOR";
            case kBossWinters: return "GENERAL BENTLEY WINTERS";
            default:           return "BOSS";
        }
    }

    // RAPTOR's plating shears: a blast, a falling structure, or a Venom-dosed
    // blade finisher. From then on he is a 650 HP heavy like any other.
    void strip_raptor(ecs::Entity e, float damage_hp, const char* how) {
        ecs::Boss* b = world_.get<ecs::Boss>(e);
        auto* hp = world_.get<ecs::Health>(e);
        if (!b || !hp || b->kind != kBossRaptor || hp->current <= 0.0f) return;
        const bool was_plated = b->stripped == 0;
        b->stripped = 1;
        hp->plates = 0;
        hp->armor_j = 0.0f;
        if (was_plated) {
            ++stats_.raptor_plates_stripped;
            char text[96];
            std::snprintf(text, sizeof text, "RAPTOR ARMOUR SHEARED (%s)", how);
            log_event("boss", text);
        }
        hp->current = std::max(0.0f, hp->current - damage_hp);
        if (hp->current <= 0.0f) npc_killed(e, 2, true);
    }

    // A boss hit by one of Kira's rounds. Returns true when the hit is fully
    // resolved here (no ordinary trauma path).
    bool boss_hit(ecs::Entity e, ecs::Boss& b, ecs::Health& hp, const ballistics::HitEvent& ev) {
        b.alerted = 1;
        if (auto* per = world_.get<ecs::Perception>(e)) { per->suspicion = 1.5f; per->witness = 1; }
        switch (b.kind) {
            case kBossPhantom:
                // a hit drops the camouflage: the suit cannot refract a wound
                b.reveal_ticks = boss_.phantom_reveal_ticks;
                b.camo = 0;
                hp.flags = static_cast<uint8_t>(hp.flags & ~ai::kFlagCamo);
                return false;
            case kBossRaptor:
                if (b.stripped) return false;
                if (ev.explosive) {
                    // a direct 40 mm: the plating shears, the blast carries on to everyone else
                    strip_raptor(e, boss_.raptor_strip_hp, "explosive");
                    player_explosion(ev.point, ev.energy_j, ev.area_m, e.index);
                    return true;
                }
                // plated: rounds spall off; no wound channel, no stagger
                hp.current = std::max(0.0f, hp.current - ev.energy_j * agent_hp_per_j_ * boss_.raptor_plated_mult);
                ++stats_.raptor_deflections;
                if (hp.current <= 0.0f) npc_killed(e, 1, true);
                return true;
            case kBossWinters: {
                // the General's exo-frame turns gunfire; only a blade finishes him
                hp.current = std::max(1.0f, hp.current - ev.energy_j * agent_hp_per_j_ * boss_.winters_gun_mult);
                ++stats_.winters_gun_hits;
                if (ev.explosive) player_explosion(ev.point, ev.energy_j, ev.area_m, e.index);
                return true;
            }
            default: return false;
        }
    }

    // CQC against a boss (called from cqc_strike before the ordinary rules).
    // Returns true when the strike was handled.
    bool boss_cqc(ecs::Entity e, ecs::Boss& b, ecs::Perception* per, cqc::Mode mode) {
        const bool venom = clock_.venom_active_mask != 0;
        if (b.kind == kBossPhantom || b.kind == kBossRaptor) {
            // never ghosted; without Venom he throws her off
            if (!venom) {
                damage_player(boss_.cqc_counter_hp, b.kind == kBossRaptor ? "RAPTOR throws Kira off the plating"
                                                                        : "PHANTOM counters the blade");
                if (per) per->suspicion = 1.5f;
                b.alerted = 1;
                ++stats_.boss_counters;
                return true;
            }
            begin_execution(e);
            return true;
        }
        if (b.kind == kBossWinters) {
            // shadow flank: he has not seen her AND she is behind his shoulders
            const auto* tf = world_.get<ecs::Transform>(e);
            float fs = 0.0f, fc = 1.0f;
            if (per) detmath::sincos(per->facing, fs, fc);
            const float dx = player_pos_.x - tf->pos[0], dz = player_pos_.z - tf->pos[2];
            const bool behind = (dx * fs + dz * fc) < 0.0f;
            if (mode == cqc::Mode::Ghost && behind) {
                ghost_takedown(e);
                log_event("boss", "SHADOW FLANK - the General never saw the blade");
                return true;
            }
            if (venom) { begin_execution(e); return true; }
            if (per) per->suspicion = 1.5f;
            b.alerted = 1;
            ++stats_.boss_counters;
            log_event("boss", "WINTERS turns into the blade - his guards close in");
            return true;
        }
        return false;
    }

    // Per-tick boss state: PHANTOM's camouflage and CQC ambush, alert latches.
    void step_bosses() {
        auto& pool = world_.pool<ecs::Boss>();
        const auto* php = world_.get<ecs::Health>(player_);
        const bool kira_up = php && php->current > 0.0f;
        for (uint32_t k = 0; k < pool.count; ++k) {
            ecs::Boss& b = pool.data[k];
            const ecs::Entity e = pool.entity_at(k);
            auto* hp = world_.get<ecs::Health>(e);
            auto* per = world_.get<ecs::Perception>(e);
            const auto* tf = world_.get<ecs::Transform>(e);
            if (!hp || !per || !tf) continue;
            if (hp->current <= 0.0f) {
                b.camo = 0;
                hp->flags = static_cast<uint8_t>(hp->flags & ~ai::kFlagCamo);
                continue;
            }
            if (!b.alerted && per->state == ai::aistate::Alert) {
                b.alerted = 1;
                char text[64];
                std::snprintf(text, sizeof text, "%s ALERTED", boss_name(b.kind));
                log_event("boss", text);
            }
            if (b.kind != kBossPhantom) continue;
            const Vec3 p{tf->pos[0], tf->pos[1], tf->pos[2], 0.0f};
            const float d = math::distance_xz(p, player_pos_);
            // Kira's Venom senses resolve the shimmer at close range
            if (clock_.venom_active_mask && d < boss_.phantom_venom_reveal_m) b.reveal_ticks = std::max(b.reveal_ticks, 30);
            b.reveal_ticks = std::max<int32_t>(0, b.reveal_ticks - static_cast<int32_t>(world_steps_));
            b.strike_cd = std::max<int32_t>(0, b.strike_cd - static_cast<int32_t>(world_steps_));
            b.camo = b.reveal_ticks == 0 ? 1 : 0;
            hp->flags = static_cast<uint8_t>(b.camo ? (hp->flags | ai::kFlagCamo) : (hp->flags & ~ai::kFlagCamo));
            if (hp->flags & kFlagGrappled) continue;
            const float dy = p.y - player_pos_.y;
            if (kira_up && per->state == ai::aistate::Alert && b.strike_cd == 0 && !grapple_.active() &&
                d < boss_.phantom_reach_m && dy < 1.0f && dy > -1.0f &&
                !geo_.line_blocked({p.x, p.y + 1.2f, p.z, 0.0f}, {player_pos_.x, player_pos_.y + 1.2f, player_pos_.z, 0.0f})) {
                damage_player(boss_.phantom_strike_hp, "PHANTOM AMBUSH - a blade out of the shimmer");
                b.strike_cd = boss_.phantom_strike_cd;
                b.reveal_ticks = boss_.phantom_reveal_ticks;
                b.camo = 0;
                hp->flags = static_cast<uint8_t>(hp->flags & ~ai::kFlagCamo);
                ++stats_.phantom_ambushes;
            }
        }
    }

    // ---- the third side ---------------------------------------------------
    // Grid and Delta Squad shoot each other on sight. The AI only reasons
    // about Kira, so the cross-faction fire is resolved here, after the AI has
    // spent this tick's trigger pulls on her.
    void step_factions(uint64_t tick) {
        auto& tf = world_.pool<ecs::Transform>();
        bool grid = false, delta = false;
        for (uint32_t i = 0; i < tf.count; ++i) {
            const auto* hp = world_.get<ecs::Health>(tf.entity_at(i));
            if (!hp || hp->current <= 0.0f || !world_.has<ecs::AgentState>(tf.entity_at(i))) continue;
            grid |= hp->team == 1;
            delta |= hp->team == 2;
        }
        if (!grid || !delta) return;
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            auto* st = world_.get<ecs::AgentState>(e);
            auto* hp = world_.get<ecs::Health>(e);
            auto* per = world_.get<ecs::Perception>(e);
            if (!st || !hp || !per || hp->current <= 0.0f || (hp->team != 1 && hp->team != 2)) continue;
            if (st->fire_cd > 0 || (hp->flags & (kFlagGrappled | ai::kFlagHoldFire))) continue;
            if (st->role == static_cast<uint8_t>(ai::Role::Phantom) || st->role == static_cast<uint8_t>(ai::Role::Winters)) continue;
            const Vec3 eye{tf.data[i].pos[0], tf.data[i].pos[1] + 1.55f, tf.data[i].pos[2], 0.0f};
            float best_d = boss_.faction_range_m;
            Vec3 aim{};
            bool found = false;
            for (uint32_t j = 0; j < tf.count; ++j) {
                if (j == i) continue;
                const ecs::Entity o = tf.entity_at(j);
                const auto* ohp = world_.get<ecs::Health>(o);
                if (!ohp || ohp->current <= 0.0f || ohp->team == hp->team || ohp->team == 0) continue;
                if (!world_.has<ecs::AgentState>(o)) continue;
                const Vec3 chest{tf.data[j].pos[0], tf.data[j].pos[1] + 1.15f, tf.data[j].pos[2], 0.0f};
                const float d = math::distance_xz(eye, chest);
                if (d >= best_d) continue;
                if (geo_.line_blocked(eye, chest)) continue;
                best_d = d;
                aim = chest;
                found = true;
            }
            if (!found) continue;
            ai::FireRequest fr{};
            fr.entity = e.index;
            fr.ordinal = i;
            fr.origin = eye;
            fr.aim = aim;
            fr.weapon = 2;
            fr.team = hp->team;
            spawn_agent_round(fr, tick);
            per->facing = detmath::atan2(aim.x - eye.x, aim.z - eye.z);
            st->fire_cd = ai_ctx_.fire_cooldown_ticks + static_cast<int32_t>((e.index * 7u + static_cast<uint32_t>(tick)) %
                                                             static_cast<uint32_t>(ai_ctx_.fire_cooldown_jitter));
            ++stats_.faction_shots;
        }
    }

    // A Grid or Delta round that hit an agent of the other side.
    void apply_npc_hit(uint32_t entity_index, const ballistics::HitEvent& ev) {
        const ecs::Entity e = resolve_entity(entity_index);
        if (e == ecs::kNullEntity) return;
        auto* hp = world_.get<ecs::Health>(e);
        if (!hp) return;
        if (hp->current <= 0.0f) { add_hit_momentum(e, ev); return; }
        float dmg = ev.energy_j * agent_hp_per_j_;
        if (ecs::Boss* b = world_.get<ecs::Boss>(e)) {
            if (b->kind == kBossRaptor && !b->stripped) dmg *= boss_.raptor_plated_mult;
            if (b->kind == kBossWinters) { hp->current = std::max(1.0f, hp->current - dmg * boss_.winters_gun_mult); return; }
        }
        hp->current = std::max(0.0f, hp->current - dmg);
        if (auto* per = world_.get<ecs::Perception>(e)) per->suspicion = std::max(per->suspicion, 1.0f);
        if (hp->current <= 0.0f) {
            npc_killed(e, 1, false);
            add_hit_momentum(e, ev);
        }
    }

    // ---- traps --------------------------------------------------------------
    [[nodiscard]] ecs::Entity named_entity(uint32_t sid) const noexcept {
        for (const NamedAgent& na : named_agents_) if (na.name == sid) return na.e;
        return ecs::kNullEntity;
    }
    [[nodiscard]] const mission::Volume* volume_named(uint32_t sid) const noexcept {
        for (const mission::Volume& v : mission_.volumes()) if (v.name_index == sid) return &v;
        return nullptr;
    }
    [[nodiscard]] bool inside_volume(uint32_t sid, Vec3 p) const noexcept {
        const mission::Volume* v = volume_named(sid);
        if (!v || p.y < v->min_y || p.y > v->max_y) return false;
        const float dx = p.x - v->cx, dz = p.z - v->cz;
        return dx * dx + dz * dz <= v->radius_m * v->radius_m;
    }

    void step_traps() {
        const auto& traps = mission_.world().traps;
        if (traps.empty()) return;
        if (trap_state_.size() != traps.size()) trap_state_.assign(traps.size(), TrapState{});
        for (size_t i = 0; i < traps.size(); ++i) {
            const mission::WorldTrap& t = traps[i];
            TrapState& ts = trap_state_[i];
            if (ts.state == 2) continue;
            if (ts.state == 0) {
                // boss triggers: the named boss, or any boss when none is named
                bool boss_alert = false, boss_dead = false;
                if (t.trigger == mission::TrapTrigger::BossAlert || t.trigger == mission::TrapTrigger::BossDead) {
                    const auto& bp = world_.pool<ecs::Boss>();
                    const ecs::Entity named = t.agent_name == 0xFFFFu ? ecs::kNullEntity : named_entity(t.agent_name);
                    for (uint32_t k = 0; k < bp.count; ++k) {
                        if (named != ecs::kNullEntity && !(bp.entity_at(k) == named)) continue;
                        const auto* hp = world_.get<ecs::Health>(bp.entity_at(k));
                        boss_alert |= bp.data[k].alerted != 0;
                        boss_dead |= hp && hp->current <= 0.0f;
                    }
                }
                bool fire = false;
                switch (t.trigger) {
                    case mission::TrapTrigger::Alarm:     fire = alarm_; break;
                    case mission::TrapTrigger::BossAlert: fire = boss_alert; break;
                    case mission::TrapTrigger::Volume:    fire = inside_volume(t.volume_name, player_pos_); break;
                    case mission::TrapTrigger::Intel:     fire = mission_intel_ > 0; break;
                    case mission::TrapTrigger::BossDead:  fire = boss_dead; break;
                }
                if (!fire) continue;
                ts.state = 1;
                ts.fuse = t.fuse_ticks;
                if (t.kind == mission::TrapKind::Explosive) log_event("trap", "rigged charge armed - fuse burning");
                if (t.kind == mission::TrapKind::LockdownDoor && t.fuse_ticks > 0) log_event("trap", "GRID LOCKDOWN countdown started");
            }
            ts.fuse -= static_cast<int32_t>(world_steps_);   // fuses burn on world time: Venom stretches them
            if (ts.fuse > 0) continue;
            ts.state = 2;
            ++stats_.traps_fired;
            fire_trap(t);
        }
    }

    void fire_trap(const mission::WorldTrap& t) {
        switch (t.kind) {
            case mission::TrapKind::LockdownDoor: {
                const NamedBox* nb = find_box(t.box_name);
                if (!nb || geo_.active(nb->box)) break;
                geo_.set_active(nb->box, true);
                destruction_events_.clear();
                destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, nb->box, box_centre(geo_, nb->box), 0.0f});
                consume_destruction_events();
                ++stats_.lockdown_doors;
                log_event("trap", "LOCKDOWN - blast door sealed");
                break;
            }
            case mission::TrapKind::Explosive:
                hazard_explosion({t.x, t.y, t.z, 0.0f}, t.joules, t.radius_m);
                break;
            case mission::TrapKind::EliteGuards: {
                const mission::Volume* v = volume_named(t.portal_name);
                if (!v) break;
                for (uint16_t n = 0; n < t.count; ++n) {
                    const Vec3 at = ring_point({v->cx, v->cy, v->cz, 0.0f}, n, t.count, 1.2f);
                    // wave 6: a response unit like the kill-squad (hunts, is not a witness)
                    const ecs::Entity g = spawn_agent(ai::Role::AtuElite, at, 6, 40, boss_.elite_hp, trauma_.plate_torso_j,
                                                      ballistics::kPlateTorso, false, player_pos_);
                    brief_hunter(g);
                    ++stats_.elite_guards_spawned;
                }
                log_event("trap", "ELITE GUARD - Winters' detail deploys");
                break;
            }
            case mission::TrapKind::DeltaStrike: {
                const mission::Volume* v = volume_named(t.portal_name);
                if (!v) break;
                const uint16_t n_total = t.count == 0 ? 1 : t.count;
                for (uint16_t n = 0; n < n_total; ++n) {
                    const Vec3 at = ring_point({v->cx, v->cy, v->cz, 0.0f}, n, n_total, 1.4f);
                    const bool lead = n == 0;
                    const ecs::Entity d = spawn_agent(lead ? ai::Role::Reaper : ai::Role::Rifleman, at, 0, 50,
                                                      lead ? boss_.reaper_hp : boss_.delta_hp, trauma_.plate_torso_j,
                                                      lead ? static_cast<uint8_t>(ballistics::kPlateTorso | ballistics::kPlateHead)
                                                           : ballistics::kPlateTorso,
                                                      false, player_pos_);
                    if (d == ecs::kNullEntity) continue;
                    world_.get<ecs::Health>(d)->team = 2;
                    brief_hunter(d);
                    if (lead) {
                        const uint32_t sid = mission_.index_of("reaper");
                        if (sid != 0xFFFFFFFFu) named_agents_.push_back({sid, d});
                    }
                    ++stats_.delta_spawned;
                }
                log_event("delta", "DELTA SQUAD - Dante 'Reaper' Riverside moves in");
                break;
            }
            case mission::TrapKind::SheriffCordon: {
                const uint16_t n_total = t.count == 0 ? 4 : t.count;
                for (uint16_t n = 0; n < n_total; ++n) {
                    const Vec3 at = ring_point(player_pos_, n, n_total, t.radius_m > 0.0f ? t.radius_m : 3.0f);
                    const ecs::Entity d = spawn_agent(ai::Role::Rifleman, at, 0, 51, boss_.delta_hp, trauma_.plate_torso_j,
                                                      ballistics::kPlateTorso, false, player_pos_);
                    if (d == ecs::kNullEntity) continue;
                    auto* dh = world_.get<ecs::Health>(d);
                    dh->team = 2;
                    dh->flags = static_cast<uint8_t>(dh->flags | ai::kFlagHoldFire);
                    ai::AgentScratch& sc = ai_scratch_[d.index];
                    sc.patrol[0] = at;
                    sc.patrol[1] = at;
                    ++stats_.delta_spawned;
                }
                sheriff_arrest_ = true;
                log_event("ending", "SHERIFF'S ARREST - Delta Squad takes Kira Rayne Hunter into custody; extradition ordered");
                break;
            }
        }
    }

    // Spawned hunters arrive ALERT with Kira's position as their contact.
    void brief_hunter(ecs::Entity e) {
        if (e == ecs::kNullEntity) return;
        auto* per = world_.get<ecs::Perception>(e);
        if (!per) return;
        per->state = ai::aistate::Alert;
        per->suspicion = 1.2f;
        per->witness = 1;
        per->last_known_pos[0] = player_pos_.x; per->last_known_pos[1] = player_pos_.y; per->last_known_pos[2] = player_pos_.z;
        per->stimulus_pos[0] = player_pos_.x; per->stimulus_pos[1] = player_pos_.y; per->stimulus_pos[2] = player_pos_.z;
    }

    [[nodiscard]] static Vec3 ring_point(Vec3 c, uint32_t n, uint32_t total, float r) noexcept {
        if (total <= 1) return c;
        float s, co;
        detmath::sincos(6.2831853f * static_cast<float>(n) / static_cast<float>(total), s, co);
        return {c.x + s * r, c.y, c.z + co * r, 0.0f};
    }

    // A rigged charge: the structure, then everyone in the radius (Kira
    // included) with a clear line to the core. Not Kira's ordnance, so it is
    // no evidence against her.
    void hazard_explosion(Vec3 at, float joules, float area) {
        ++stats_.blasts;
        emit_sound(audio::Sound::Explosion, {at.x, at.y + 0.3f, at.z, 0.0f});
        ++stats_.hazard_blasts;
        destruction_events_.clear();
        vehicles::blast_structure(graph_, geo_, at, joules, area, destruction_events_);
        for (uint32_t b = 0; b < geo_.count(); ++b) {
            if (!geo_.active(b) || !(geo_.box_flags(b) & world::flags::Destructible)) continue;
            const Vec3 c = box_centre(geo_, b);
            if (math::distance_xz(c, at) > area) continue;
            geo_.set_active(b, false);
            destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, b, c, 0.0f});
        }
        consume_destruction_events();
        log_event("blast", "rigged charge detonated");
        noise_pos_ = at;
        noise_strength_ = std::max(noise_strength_, 1.0f);
        const Vec3 core{at.x, at.y + 0.3f, at.z, 0.0f};
        {
            const Vec3 chest{player_pos_.x, player_pos_.y + 1.0f, player_pos_.z, 0.0f};
            const float d = math::distance(core, chest);
            if (d < area && !geo_.line_blocked(core, chest)) {
                const float f = 1.0f - d / area;
                damage_player(joules * f * f * boss_.hazard_hp_per_j, "caught in a rigged blast");
            }
        }
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            if (!world_.has<ecs::AgentState>(e)) continue;
            auto* hp = world_.get<ecs::Health>(e);
            if (!hp || hp->team == 0) continue;
            const Vec3 chest{tf.data[i].pos[0], tf.data[i].pos[1] + 1.0f, tf.data[i].pos[2], 0.0f};
            const float d = math::distance(core, chest);
            if (d > area || geo_.line_blocked(core, chest)) continue;
            const float f = 1.0f - d / area;
            if (hp->current > 0.0f) {
                if (ecs::Boss* bs = world_.get<ecs::Boss>(e)) {
                    if (bs->kind == kBossRaptor) { strip_raptor(e, boss_.raptor_strip_hp, "rigged blast"); continue; }
                    if (bs->kind == kBossWinters) continue;
                }
                hp->current = std::max(0.0f, hp->current - joules * f * f * trauma_.blast_scale * agent_hp_per_j_);
                if (hp->current <= 0.0f) npc_killed(e, 2, false);
            }
            if (hp->current <= 0.0f) {
                const ballistics::WeaponSpec& g = weapons_.get(WeaponId::Grenade40mm);
                blast_push(e, at, g.mass_g * 0.001f * g.velocity_mps * f * f);
            }
        }
    }

    // A structural member that came down: a plated RAPTOR under it loses the
    // plating (and a good part of his health).
    void debris_on_bosses(uint32_t box) {
        if (box == world::kNoBox || box >= geo_.count()) return;
        const Vec3 mn = geo_.box_min(box), mx = geo_.box_max(box);
        auto& pool = world_.pool<ecs::Boss>();
        for (uint32_t k = 0; k < pool.count; ++k) {
            if (pool.data[k].kind != kBossRaptor || pool.data[k].stripped) continue;
            const ecs::Entity e = pool.entity_at(k);
            const auto* tf = world_.get<ecs::Transform>(e);
            if (!tf) continue;
            const float m = boss_.raptor_debris_m;
            if (tf->pos[0] < mn.x - m || tf->pos[0] > mx.x + m || tf->pos[2] < mn.z - m || tf->pos[2] > mx.z + m) continue;
            if (mx.y < tf->pos[1] + 0.5f) continue;     // it has to come down on him
            strip_raptor(e, boss_.raptor_strip_hp, "structural collapse");
        }
    }

    // ======================================================================
    //  WS-4: corpses and ragdoll root motion
    // ======================================================================
    ecs::Corpse& mark_corpse(ecs::Entity e, uint8_t cause, uint64_t severed) {
        ecs::Corpse* c = world_.get<ecs::Corpse>(e);
        if (!c) {
            world_.add<ecs::Corpse>(e, ecs::Corpse{});
            c = world_.get<ecs::Corpse>(e);
            c->cause = cause;
        }
        c->severed_lo |= static_cast<uint32_t>(severed & 0xFFFFFFFFull);
        c->severed_hi |= static_cast<uint32_t>(severed >> 32);
        return *c;
    }

    // Projectile momentum into a body that died this tick. Launch speed is
    // multiplier x momentum / body mass (x2.5 under Venom), capped; the
    // launch threshold is applied when the corpse first integrates, so the
    // whole of a shotgun pattern counts.
    void add_hit_momentum(ecs::Entity e, const ballistics::HitEvent& ev) {
        ecs::Corpse* c = world_.get<ecs::Corpse>(e);
        if (!c || c->ticks != 0 || ev.explosive) return;
        const ballistics::WeaponSpec& spec = weapons_.get(static_cast<WeaponId>(ev.weapon));
        const float pellets = spec.pellets == 0 ? 1.0f : static_cast<float>(spec.pellets);
        const float momentum = spec.mass_g * 0.001f / pellets * ev.speed_mps;
        float dv = ragdoll_mult_ * momentum / ragdoll_mass_;
        if (clock_.venom_active_mask) dv *= ragdoll_venom_mul_;
        const float l = std::sqrt(ev.dir.x * ev.dir.x + ev.dir.z * ev.dir.z);
        if (l < 1e-5f) return;
        c->vel[0] += ev.dir.x / l * dv;
        c->vel[2] += ev.dir.z / l * dv;
        c->vel[1] += dv * ragdoll_lift_;
    }

    // Radial push from a blast centre (impulse in N s, already falloff-scaled).
    void blast_push(ecs::Entity e, Vec3 centre, float impulse) {
        ecs::Corpse* c = world_.get<ecs::Corpse>(e);
        const auto* tf = world_.get<ecs::Transform>(e);
        if (!c || !tf || c->ticks != 0) return;
        float dx = tf->pos[0] - centre.x, dz = tf->pos[2] - centre.z;
        float l = std::sqrt(dx * dx + dz * dz);
        if (l < 1e-3f) { dx = 0.0f; dz = 1.0f; l = 1.0f; }
        float dv = ragdoll_mult_ * impulse / ragdoll_mass_;
        if (clock_.venom_active_mask) dv *= ragdoll_venom_mul_;
        c->vel[0] += dx / l * dv;
        c->vel[2] += dz / l * dv;
        c->vel[1] += dv * ragdoll_lift_ * 1.5f;
    }

    // Kira's explosive ordnance (40 mm, structural charge): structure first,
    // then every Grid body in the radius with a clear line, launched outward.
    void player_explosion(Vec3 at, float joules, float area, uint32_t skip_index) {
        ++stats_.blasts;
        emit_sound(audio::Sound::Explosion, {at.x, at.y + 0.3f, at.z, 0.0f});
        destruction_events_.clear();
        vehicles::blast_structure(graph_, geo_, at, joules, area, destruction_events_);
        for (uint32_t b = 0; b < geo_.count(); ++b) {
            if (!geo_.active(b)) continue;
            if (!(geo_.box_flags(b) & world::flags::Destructible)) continue;
            const Vec3 c = box_centre(geo_, b);
            if (math::distance_xz(c, at) > area) continue;
            geo_.set_active(b, false);
            destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, b, c, 0.0f});
        }
        heat_.add(heat::Evidence::Destruction, 1.5f);
        log_event("blast", "explosive ordnance detonated");
        consume_destruction_events();

        const Vec3 core{at.x, at.y + 0.3f, at.z, 0.0f};
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            if (e.index == skip_index || !world_.has<ecs::AgentState>(e)) continue;
            auto* hp = world_.get<ecs::Health>(e);
            if (!hp || hp->team == 0) continue;
            const Vec3 chest{tf.data[i].pos[0], tf.data[i].pos[1] + 1.0f, tf.data[i].pos[2], 0.0f};
            const float d = math::distance(core, chest);
            if (d > area || geo_.line_blocked(core, chest)) continue;
            const float f = 1.0f - d / area;
            const float k = f * f;
            const bool was_alive = hp->current > 0.0f;
            if (was_alive) {
                if (ecs::Boss* bs = world_.get<ecs::Boss>(e)) {
                    bs->alerted = 1;
                    if (bs->kind == kBossRaptor) { strip_raptor(e, boss_.raptor_strip_hp, "explosive"); continue; }
                    if (bs->kind == kBossWinters) {
                        hp->current = std::max(1.0f, hp->current - joules * k * trauma_.blast_scale * agent_hp_per_j_);
                        continue;
                    }
                }
            }
            if (was_alive) {
                hp->current = std::max(0.0f, hp->current - joules * k * trauma_.blast_scale * agent_hp_per_j_);
                if (auto* per = world_.get<ecs::Perception>(e)) { per->suspicion = 1.5f; per->witness = 1; }
                if (hp->current <= 0.0f) {
                    ++stats_.agents_killed;
                    const auto* st = world_.get<ecs::AgentState>(e);
                    if (st && st->wave != 0) ++stats_.grid_units_killed;
                    heat_.add(heat::Evidence::Kill, 1.0f);
                    if (ai::AgentAi::interrupt_radio(world_, e)) { ++stats_.radio_interrupts; ++radio_interrupted_; }
                    mark_corpse(e, 2, 0);
                }
            }
            if (hp->current <= 0.0f) {
                const ballistics::WeaponSpec& g = weapons_.get(WeaponId::Grenade40mm);
                blast_push(e, at, g.mass_g * 0.001f * g.velocity_mps * k);
            }
        }
    }

    // Root motion for every body still moving: gravity, a swept horizontal
    // move at hip height, ground friction, and impacts. A body that hits a
    // destructible prop with more kinetic energy than the material can take
    // goes through it (glass, drywall); a structural member takes a fraction
    // of the energy; anything else stops it. World time group.
    void step_corpses() {
        auto& pool = world_.pool<ecs::Corpse>();
        const float dt = (1.0f / 60.0f) * clock_.world_scale();
        for (uint32_t k = 0; k < pool.count; ++k) {
            ecs::Corpse& c = pool.data[k];
            const ecs::Entity e = pool.entity_at(k);
            auto* tf = world_.get<ecs::Transform>(e);
            if (!tf) continue;
            if (c.ticks == 0) {
                const float sp = std::sqrt(c.vel[0] * c.vel[0] + c.vel[2] * c.vel[2]);
                if (sp < ragdoll_min_mps_) {
                    c.vel[0] = c.vel[1] = c.vel[2] = 0.0f;       // crumples where it stood
                } else {
                    if (sp > ragdoll_max_mps_) {
                        const float s = ragdoll_max_mps_ / sp;
                        c.vel[0] *= s; c.vel[2] *= s;
                    }
                    c.vel[1] = std::min(c.vel[1], ragdoll_max_mps_ * 0.4f);
                    ++stats_.ragdoll_launches;
                    log_event("ragdoll", "body launched by a fatal high-energy hit");
                }
            }
            if (c.ticks < 0x7FFFFFFF) ++c.ticks;
            if (c.vel[0] == 0.0f && c.vel[1] == 0.0f && c.vel[2] == 0.0f) continue;

            Vec3 p{tf->pos[0], tf->pos[1], tf->pos[2], 0.0f};
            float sp = std::sqrt(c.vel[0] * c.vel[0] + c.vel[2] * c.vel[2]);
            if (sp > 1e-4f) {
                const float travel = sp * dt;
                const Vec3 dir{c.vel[0] / sp, 0.0f, c.vel[2] / sp, 0.0f};
                const Vec3 hip{p.x, p.y + 0.5f, p.z, 0.0f};
                const world::Hit h = geo_.raycast(hip, dir, travel + 0.3f);
                if (h.hit && h.box != world::kNoBox) {
                    const float ke = 0.5f * ragdoll_mass_ * sp * sp;
                    const uint32_t b = h.box;
                    const uint8_t fl = geo_.box_flags(b);
                    const uint32_t member = graph_.member_for_box(b);
                    bool broke = false;
                    if (fl & world::flags::Destructible) {
                        destruction_events_.clear();
                        if (member != world::kNoBox) {
                            const float j = (fl & world::flags::Structural) ? ke * ragdoll_struct_k_ : ke;
                            broke = graph_.apply_energy(geo_, member, j, destruction_events_);
                        } else if (ke > material_cost_[static_cast<uint32_t>(geo_.material(b)) < 5 ? static_cast<uint32_t>(geo_.material(b)) : 4u]) {
                            geo_.set_active(b, false);
                            destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, b, h.point, 0.0f});
                            destruction_events_.push_back({destruction::EventKind::EvidenceCreated, 0, b, h.point, 1.0f});
                            broke = true;
                        }
                        consume_destruction_events();
                    }
                    c.impacts = static_cast<uint16_t>(c.impacts + 1);
                    ++stats_.ragdoll_impacts;
                    if (broke) {
                        ++stats_.ragdoll_props_broken;
                        heat_.add(heat::Evidence::Destruction, 0.5f);
                        log_event("ragdoll", "body smashed through a prop");
                        c.vel[0] *= 0.6f; c.vel[2] *= 0.6f;
                        p.x += dir.x * travel * 0.6f;
                        p.z += dir.z * travel * 0.6f;
                    } else {
                        const float stop = std::max(0.0f, h.t - 0.3f);
                        p.x += dir.x * stop;
                        p.z += dir.z * stop;
                        c.vel[0] = 0.0f; c.vel[2] = 0.0f;
                    }
                } else {
                    p.x += dir.x * travel;
                    p.z += dir.z * travel;
                }
            }
            // vertical: gravity onto whatever is below
            c.vel[1] -= gravity_ * dt;
            p.y += c.vel[1] * dt;
            const world::Hit g = geo_.raycast_vertical({p.x, p.y + 0.6f, p.z, 0.0f}, -1.0f, 40.0f);
            const float ground = g.hit ? g.point.y : -1.0f;
            bool grounded = false;
            if (p.y <= ground) { p.y = ground; c.vel[1] = 0.0f; grounded = true; }
            if (grounded) {
                sp = std::sqrt(c.vel[0] * c.vel[0] + c.vel[2] * c.vel[2]);
                const float ns = std::max(0.0f, sp - ragdoll_friction_ * dt);
                if (ns < 0.05f) { c.vel[0] = 0.0f; c.vel[2] = 0.0f; }
                else { c.vel[0] *= ns / sp; c.vel[2] *= ns / sp; }
            }
            tf->pos[0] = p.x; tf->pos[1] = p.y; tf->pos[2] = p.z;
        }
    }

    struct TargetArrays {
        float x[ecs::kMaxEntities]{}, y[ecs::kMaxEntities]{}, z[ecs::kMaxEntities]{};
        float radius[ecs::kMaxEntities]{}, height[ecs::kMaxEntities]{};
        uint8_t faction[ecs::kMaxEntities]{}, alive[ecs::kMaxEntities]{};
        uint32_t entity[ecs::kMaxEntities]{};
        uint32_t count = 0;
        uint32_t agent_indices[ecs::kMaxEntities]{};
    };

    void build_target_view(TargetArrays& arr, ballistics::TargetView& view) {
        arr.count = 0;
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count && arr.count < ecs::kMaxEntities; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            const auto* hp = world_.get<ecs::Health>(e);
            if (!hp) continue;
            const uint32_t k = arr.count++;
            arr.x[k] = tf.data[i].pos[0];
            arr.y[k] = tf.data[i].pos[1];
            arr.z[k] = tf.data[i].pos[2];
            arr.radius[k] = (e == player_) ? move_.radius : 0.38f;
            arr.height[k] = (e == player_) ? move_.height : 1.75f;
            arr.faction[k] = static_cast<uint8_t>(hp->team == 0 ? ballistics::Faction::Player
                                                  : hp->team == 2 ? ballistics::Faction::Delta
                                                                  : ballistics::Faction::Grid);
            arr.alive[k] = (hp->current > 0.0f) ? 1 : 0;
            arr.entity[k] = e.index;
            arr.agent_indices[k] = i;
        }
        view.count = arr.count;
        view.x = arr.x; view.y = arr.y; view.z = arr.z;
        view.radius = arr.radius; view.height = arr.height;
        view.entity = arr.entity; view.faction = arr.faction; view.alive = arr.alive;
    }

    void step_projectiles(uint64_t tick) {
        TargetArrays targets{};
        ballistics::TargetView view{};
        build_target_view(targets, view);

        hits_.clear();
        // Venom multiplies kinetic transfer (dossier 6.6) — applied once here so
        // every downstream system sees the same energy.
        ballistics::ProjectileSolver::step(projectiles_, geo_, view, weapons_, material_cost_, tick,
                                           clock_.venom_active_mask ? venom_impact_ : 1.0f, hits_);

        for (const ballistics::HitEvent& ev : hits_) {
            if (ev.faction == static_cast<uint8_t>(ballistics::Faction::Player)) {
                if (ev.target != ballistics::kNoAgent) {
                    apply_hit_to_target(targets.entity[ev.target], ev);
                } else {
                    apply_hit_to_geometry(ev);
                }
            } else {
                if (ev.target != ballistics::kNoAgent) {
                    const uint32_t ent = targets.entity[ev.target];
                    if (ent == player_.index) apply_hit_to_player(ev);
                    else apply_npc_hit(ent, ev);          // Grid <-> Delta Squad (WS-5)
                } else {
                    // enemy fire damages infrastructure too, but never the graph
                    // in a way the player cannot see
                    apply_hit_to_geometry(ev, /*player_owned=*/false);
                }
            }
        }
    }

    void apply_hit_to_player(const ballistics::HitEvent& ev) {
        auto* hp = world_.get<ecs::Health>(player_);
        if (!hp || hp->current <= 0.0f) return;
        if (dev_.god) return;                                  // console god
        // Locational plates take the hit first, exactly like an NPC (Heavy/Raptor
        // grade armour: one plate, one free hit).
        const auto* ptf = world_.get<ecs::Transform>(player_);
        const uint8_t zone = ballistics::ProjectileSolver::zone_from_height(
            ev.point.y, ptf ? ptf->pos[1] : 0.0f, move_.height);
        const uint8_t bit = zone == 0 ? ballistics::kPlateHead
                          : zone == 1 ? ballistics::kPlateTorso : ballistics::kPlateLimb;
        float energy = ev.energy_j;
        if (hp->plates & bit) {
            hp->plates = static_cast<uint8_t>(hp->plates & ~bit);
            energy = std::max(0.0f, energy - hp->armor_j);
            ++stats_.player_plate_breaks;
            log_event("plate", "Kira's plate absorbed the hit");
        }
        // Overcharge buffer absorbs damage first (dossier 6.6)
        float remaining = energy * player_hp_per_j_;
        if (hp->overcharge > 0.0f) {
            const float absorbed = std::min(hp->overcharge, remaining);
            hp->overcharge -= absorbed;
            remaining -= absorbed;
        }
        hp->current = std::max(0.0f, hp->current - remaining);
        last_player_hit_tick_ = clock_.tick;
        stats_.player_damage_j += energy;
        ++stats_.player_damage_ticks;
        if (hp->current <= 0.0f) log_event("death", "KIRA DOWN - mission failed");
    }

    void apply_hit_to_target(uint32_t entity_index, const ballistics::HitEvent& ev) {
        // Resolve the entity from its index (handles are generational, but the
        // target view was built this tick from live entities).
        ecs::Entity ent{entity_index, 0xFFFFFFFFu};
        ecs::Entity resolved = ecs::kNullEntity;
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            if (tf.entity_at(i).index == entity_index) { resolved = tf.entity_at(i); break; }
        }
        (void)ent;
        if (resolved == ecs::kNullEntity) return;
        auto* hp = world_.get<ecs::Health>(resolved);
        auto* per = world_.get<ecs::Perception>(resolved);
        auto* st = world_.get<ecs::AgentState>(resolved);
        if (!hp) return;
        if (hp->current <= 0.0f) {
            // the rest of a shotgun pattern landing on a body that died this
            // tick still carries momentum into the ragdoll
            add_hit_momentum(resolved, ev);
            if (ev.explosive) player_explosion(ev.point, ev.energy_j, ev.area_m, resolved.index);
            return;
        }
        if (ecs::Boss* boss = world_.get<ecs::Boss>(resolved)) {
            if (boss_hit(resolved, *boss, *hp, ev)) return;
        }

        const auto* tr = world_.get<ecs::Transform>(resolved);
        const uint8_t zone = ballistics::ProjectileSolver::zone_from_height(
            ev.point.y, tr->pos[1], 1.75f);
        const uint32_t bone_index = entity_index * 7u + static_cast<uint32_t>(ev.weapon);
        ballistics::TraumaResult trauma = ballistics::resolve_trauma(
            ev.energy_j, zone, hp->armor_j, hp->plates, bone_index, trauma_);

        if (trauma.plate_broken) {
            const uint8_t bit = zone == 0 ? ballistics::kPlateHead
                              : zone == 1 ? ballistics::kPlateTorso : ballistics::kPlateLimb;
            hp->plates = static_cast<uint8_t>(hp->plates & ~bit);
            ++stats_.plate_breaks;
        }

        ++stats_.trauma_events;
        if (trauma.arterial) ++stats_.arterial_events;
        if (trauma.severed_bone_bitmask) {
            ++stats_.severed_events;
            hp->current = 0.0f;
            ++stats_.agents_killed;
            if (st && st->wave != 0) ++stats_.grid_units_killed;
            // A kill inside the 1.5 s radio window cuts the broadcast: the
            // caller never finishes the sector alarm.
            if (ai::AgentAi::interrupt_radio(world_, resolved)) {
                ++stats_.radio_interrupts;
                ++radio_interrupted_;
                log_event("radio", "RADIO INTERRUPTED - caller down");
            }
            heat_.add(heat::Evidence::Kill, 1.0f);
            heat_.add(heat::Evidence::Camera, 0.5f);
            log_event("trauma", "skeletal discontinuity - arterial event");
            log_boss_down(resolved);
            // Terror AOE: nearby brains spike C_TERROR_FLINCH
            spike_terror(tr->pos[0], tr->pos[2], 12.0f, 2.2f);
            mark_corpse(resolved, ev.explosive ? 2 : 1, trauma.severed_bone_bitmask);
            add_hit_momentum(resolved, ev);
        } else {
            // hydrostatic stagger reduces health by absorbed joules / 12
            hp->current = std::max(0.0f, hp->current - trauma.absorbed_j * agent_hp_per_j_);
            if (hp->current <= 0.0f) {
                ++stats_.agents_killed;
                if (st && st->wave != 0) ++stats_.grid_units_killed;
                mark_corpse(resolved, ev.explosive ? 2 : 1, 0);
                add_hit_momentum(resolved, ev);
                heat_.add(heat::Evidence::Kill, 1.0f);
                log_boss_down(resolved);
                if (ai::AgentAi::interrupt_radio(world_, resolved)) {
                    ++stats_.radio_interrupts;
                    ++radio_interrupted_;
                    log_event("radio", "RADIO INTERRUPTED - caller down");
                }
            }
        }
        if (per) {
            per->suspicion = 1.5f;
            per->witness = 1;
        }
        if (st && st->fire_cd < 6) st->fire_cd = 6;
        // a 40 mm that lands on a body still detonates (WS-4: radial blast)
        if (ev.explosive) player_explosion(ev.point, ev.energy_j, ev.area_m, resolved.index);
    }

    void spike_terror(float x, float z, float radius, float amount) {
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            if (!world_.has<ecs::AgentState>(e)) continue;
            const float d = std::sqrt((tf.data[i].pos[0] - x) * (tf.data[i].pos[0] - x) +
                                      (tf.data[i].pos[2] - z) * (tf.data[i].pos[2] - z));
            if (d > radius) continue;
            ai::AgentScratch& sc = ai_scratch_[e.index];
            if (!sc.steer_initialised) {
                for (uint32_t c = 0; c < ai::kConceptCount; ++c) { sc.steer_add[c] = 0.0f; sc.steer_mul[c] = 1.0f; }
                sc.steer_initialised = 1;
            }
            sc.steer_add[ai::C_TERROR_FLINCH] = std::max(sc.steer_add[ai::C_TERROR_FLINCH],
                                                         amount * (1.0f - d / radius));
            ++stats_.terror_spikes;
        }
    }

    void apply_hit_to_geometry(const ballistics::HitEvent& ev, bool player_owned = true) {
        // structural member? route the energy through the graph
        const uint32_t member = graph_.member_for_box(ev.box);
        if (ev.explosive) {
            player_explosion(ev.point, ev.energy_j, ev.area_m, 0xFFFFFFFFu);
            return;
        }
        if (member != world::kNoBox) {
            destruction_events_.clear();
            if (graph_.apply_energy(geo_, member, ev.energy_j, destruction_events_)) {
                log_event("collapse", "load-bearing member failed");
                if (player_owned) heat_.add(heat::Evidence::Destruction, 1.0f);
            }
            consume_destruction_events();
            return;
        }
        if ((geo_.box_flags(ev.box) & world::flags::Destructible) && ev.energy_j > material_cost_[ev.material]) {
            geo_.set_active(ev.box, false);
            destruction_events_.clear();
            destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, ev.box, ev.point, 0.0f});
            destruction_events_.push_back({destruction::EventKind::EvidenceCreated, 0, ev.box, ev.point, 1.0f});
            consume_destruction_events();
            if (player_owned) heat_.add(heat::Evidence::Destruction, 0.5f);
            log_event("breach", "destructible surface removed");
        }
    }

    void apply_agent_fire(const ai::AiOutcome& outcome, uint64_t tick) {
        for (uint32_t i = 0; i < outcome.fire_count; ++i) spawn_agent_round(outcome.fires[i], tick);
    }

    void spawn_agent_round(const ai::FireRequest& fr, uint64_t tick) {
        {
            const WeaponId wid = static_cast<WeaponId>(fr.weapon);
            const ballistics::WeaponSpec& spec = weapons_.get(wid);
            core::Pcg32 rng = core::make_stream(seed_, core::RngSystem::Ballistics,
                                                tick * 31ull + fr.entity * 7ull + 3ull);
            // Marksmanship: a deterministic accuracy roll from the ballistics
            // PCG stream. A missed roll throws the round wide by a fixed arc, so
            // Grid infantry cannot delete the player at conversational range.
            const float spread = agent_spread_rad_;
            const float roll = rng.next_f01();
            const float wild = (roll < agent_accuracy_)
                                   ? 0.0f
                                   : ((roll < 0.5f * (1.0f + agent_accuracy_)) ? -agent_wild_arc_
                                                                               : agent_wild_arc_);
            Vec3 dir = math::normalize_xz(fr.aim - fr.origin);
            dir = math::normalize_xz({dir.x + wild + rng.next_range(-spread, spread), dir.y,
                                      dir.z + rng.next_range(-spread, spread), 0.0f});
            const Vec3 v{dir.x * spec.velocity_mps, dir.y * spec.velocity_mps, dir.z * spec.velocity_mps, 0.0f};
            (void)projectiles_.spawn(fr.origin, v, spec, fr.entity,
                                     fr.team == 2 ? ballistics::Faction::Delta : ballistics::Faction::Grid, wid);
            ++stats_.agent_shots;
            emit_sound(audio::Sound::Gunshot, fr.origin,
                       wid == WeaponId::Autocannon20mm ? 1.6f : (wid == WeaponId::Marksman762 ? 1.15f : 1.0f));
            emit_snap(fr.origin, dir, spec.velocity_mps);
            if (noise_strength_ < spec.loudness) {
                noise_pos_ = fr.origin;
                noise_strength_ = spec.loudness;
            }
        }
    }

    // ======================================================================
    //  phase 5: vehicles
    // ======================================================================
    void update_vehicles(const CommandFrame& cmd) {
        float throttle = 0.0f;
        float steer = 0.0f;
        if (player_vehicle_ != vehicles::kNoVehicle) {
            throttle = math::branchless_clamp(cmd.move_z, -1.0f, 1.0f);
            steer = math::branchless_clamp(cmd.move_x, -1.0f, 1.0f);
            if (throttle == 0.0f && cmd.sprint) throttle = 1.0f;
        }
        vehicles_.update(geo_, veh_table_, throttle, steer, player_vehicle_, (1.0f / 60.0f) * clock_.world_scale(),
                         world_subtick_delta_, (1.0f / 60.0f) * clock_.player_scale());
        if (player_vehicle_ != vehicles::kNoVehicle) {
            player_pos_ = vehicles_.pos[player_vehicle_];
        }
    }

    void fire_vehicle_cannon(uint32_t v, Vec3 dir) {
        if (vehicles_.cooldown[v] > 0) return;
        const auto type = vehicles_.type_at(v);
        const vehicles::VehicleSpec& spec = veh_table_.get(type);
        // Firing is aimed from the hull and must not require an expensive raycast
        // per tick; the cannon cooldown gates it to ~1 shot/second.
        Vec3 impact{};
        uint32_t hit_box = world::kNoBox;
        (void)vehicles_.fire_cannon(v, dir, geo_, veh_table_, impact, hit_box);
        vehicles_.cooldown[v] = veh_table_.cannon_cooldown();
        ++stats_.vehicle_shells;
        destruction_events_.clear();
        vehicles::blast_structure(graph_, geo_, impact, spec.cannon_j, 3.2f, destruction_events_);
        for (uint32_t b = 0; b < geo_.count(); ++b) {
            if (!geo_.active(b)) continue;
            if (!(geo_.box_flags(b) & world::flags::Destructible)) continue;
            const Vec3 c = box_centre(geo_, b);
            if (math::distance_xz(c, impact) > 3.2f) continue;
            geo_.set_active(b, false);
            destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, b, c, 0.0f});
        }
        consume_destruction_events();
        heat_.add(heat::Evidence::Destruction, 2.0f);
        log_event("cannon", "heavy ordnance impact");
    }

    // ======================================================================
    //  phase 6: destruction consequences
    // ======================================================================
    // ======================================================================
    //  WS-6: sound emission. Every cue is evaluated against Kira's ears by the
    //  acoustic raycaster the moment it happens; the trace carries the result
    //  to the studio's WebAudio synth. Presentation only: nothing here is read
    //  back by gameplay.
    // ======================================================================
    [[nodiscard]] uint64_t master_subtick() const noexcept {
        return clock_.tick * static_cast<uint64_t>(subticks_per_tick_);
    }
    [[nodiscard]] Vec3 ears() const noexcept { return {player_pos_.x, player_pos_.y + 1.6f, player_pos_.z, 0.0f}; }

    void emit_sound(audio::Sound kind, Vec3 pos, float level_scale = 1.0f) {
        if (cues_.size() >= 64) return;
        audio::Cue c{};
        c.tick = clock_.tick;
        c.kind = kind;
        c.pos = pos;
        c.r = acoustics_.evaluate(geo_, pos, ears(), kind, level_scale);
        c.delay_sub = audio::spec(kind).delay_sub;
        if (audio::spec(kind).ducks) {
            // hitstop: duck ambient + music, the transient lands when it ends
            c.delay_sub += hitstop_.trigger(master_subtick());
            ++stats_.hitstop_ducks;
        }
        cues_.push_back(c);
        ++stats_.sound_cues;
    }

    // A supersonic round that passes within 2.5 m of Kira's head cracks
    // past her: the cue sits at the closest point of its line of flight.
    void emit_snap(Vec3 origin, Vec3 dir, float velocity_mps) {
        if (velocity_mps <= audio::kSpeedOfSound) return;
        Vec3 cp{};
        float miss = 0.0f;
        if (!audio::snap_point(origin, dir, ears(), cp, miss)) return;
        if (geo_.line_blocked(origin, cp)) return;        // the round stopped in a wall first
        emit_sound(audio::Sound::Snap, cp, 1.0f - 0.3f * (miss / 2.5f));
    }

    void step_ambient_sounds(uint64_t t) {
        // a Grid radio keying up (the tick its 90-tick window opens)
        const auto& pp = world_.pool<ecs::Perception>();
        for (uint32_t k = 0; k < pp.count; ++k) {
            if (pp.data[k].radio_timer_ticks != 90) continue;
            const ecs::Entity e = pp.entity_at(k);
            const auto* tf = world_.get<ecs::Transform>(e);
            const auto* hp = world_.get<ecs::Health>(e);
            if (!tf || !hp || hp->current <= 0.0f) continue;
            emit_sound(audio::Sound::Radio, {tf->pos[0], tf->pos[1] + 1.5f, tf->pos[2], 0.0f});
        }
        // rotorcraft that are flying (a crew or Kira at the stick)
        if (t % 30 == 0) {
            for (uint32_t i = 0; i < vehicles::kMaxVehicles; ++i) {
                if (!vehicles_.active_at(i) || vehicles_.type_at(i) != vehicles::VehicleType::Apache) continue;
                if (vehicles_.health[i] <= 0.0f) continue;
                if (vehicles_.role[i] == 0 && vehicles_.driver[i] == vehicles::kNoDriver) continue;
                emit_sound(audio::Sound::Rotor, vehicles_.pos[i]);
            }
        }
        // the Venom heartbeat: 100 bpm on the master clock, first beat on injection
        if (clock_.venom_active_mask != 0) {
            if (--heartbeat_cd_ <= 0) {
                emit_sound(audio::Sound::Heartbeat, {player_pos_.x, player_pos_.y + 1.3f, player_pos_.z, 0.0f});
                heartbeat_cd_ = 36;
            }
        } else {
            heartbeat_cd_ = 0;
        }
    }

    void fill_trace_cues(TraceSample& s) {
        s.duck_gain = hitstop_.ambient_gain(master_subtick());
        {
            const ai::BeliefSummary bs = belief_.summary(player_pos_.x, player_pos_.z);
            s.belief_updates = bs.updates;
            s.belief_suspect = bs.suspect;
            s.belief_locked = bs.locked;
            s.belief_kira = bs.kira;
            s.belief_top_count = bs.top_count;
            for (uint32_t k = 0; k < bs.top_count; ++k) {
                s.belief_top[k][0] = bs.top[k].x; s.belief_top[k][1] = bs.top[k].z; s.belief_top[k][2] = bs.top[k].log_odds;
            }
        }
        const size_t n = cue_backlog_.size();
        std::vector<uint32_t> keep(n);
        for (uint32_t i = 0; i < n; ++i) keep[i] = i;
        if (n > kMaxTraceCues) {
            // keep the loudest (ducking cues first), then restore emission order
            std::stable_sort(keep.begin(), keep.end(), [&](uint32_t a, uint32_t b) {
                const audio::Cue& ca = cue_backlog_[a];
                const audio::Cue& cb = cue_backlog_[b];
                const int da = audio::spec(ca.kind).ducks, db = audio::spec(cb.kind).ducks;
                if (da != db) return da > db;
                return ca.r.direct_gain + ca.r.lfe_sub_gain > cb.r.direct_gain + cb.r.lfe_sub_gain;
            });
            keep.resize(kMaxTraceCues);
            std::sort(keep.begin(), keep.end());
            s.cues_dropped = static_cast<uint32_t>(n - kMaxTraceCues);
        }
        for (const uint32_t i : keep) {
            const audio::Cue& c = cue_backlog_[i];
            float* o = s.cues[s.cue_count++];
            o[0] = static_cast<float>(c.tick);
            o[1] = static_cast<float>(c.kind);
            o[2] = c.pos.x; o[3] = c.pos.y; o[4] = c.pos.z;
            o[5] = c.r.direct_gain;
            o[6] = c.r.occluded_lowpass_hz;
            o[7] = c.r.room_size_reverb_decay;
            o[8] = c.r.lfe_sub_gain;
            o[9] = c.r.lfe_hz;
            o[10] = static_cast<float>(c.delay_sub) * 1000.0f / (60.0f * static_cast<float>(subticks_per_tick_));
            o[11] = static_cast<float>(c.r.path);
        }
        cue_backlog_.clear();
    }

    void consume_destruction_events() {
        for (const destruction::DestructEvent& ev : destruction_events_) {
            switch (ev.kind) {
                case destruction::EventKind::NavmeshInvalidate: {
                    const Vec3 mn = geo_.box_min(ev.box);
                    const Vec3 mx = geo_.box_max(ev.box);
                    nav_.invalidate_rect(mn.x - 1.0f, mx.x + 1.0f, mn.z - 1.0f, mx.z + 1.0f);
                    stats_.nav_cells_rebuilt += nav_.rebuild_dirty(geo_, 6.0f);
                    ++stats_.nav_invalidations;
                    break;
                }
                case destruction::EventKind::OcclusionInvalidate:
                    ++occlusion_generation_;
                    break;
                case destruction::EventKind::LightProbeInvalidate:
                    ++light_probe_generation_;
                    ++stats_.light_probe_invalidations;
                    break;
                case destruction::EventKind::AcousticPortalOpen:
                    ++stats_.acoustic_portals_opened;
                    acoustics_.add_portal(ev.box);
                    break;
                case destruction::EventKind::CoverCreated:
                    ++stats_.cover_pieces_created;
                    break;
                case destruction::EventKind::EvidenceCreated:
                    ++stats_.evidence_created;
                    heat_.add(heat::Evidence::Camera, 0.2f);
                    break;
                case destruction::EventKind::MemberCracking:
                    log_event("crack", "structural member overloaded - failing");
                    break;
                case destruction::EventKind::CollapseComplete:
                    log_event("collapse", "structural collapse complete");
                    break;
                case destruction::EventKind::MemberDestroyed:
                    heat_.add(heat::Evidence::Destruction, 1.0f);
                    emit_sound(audio::Sound::Collapse, ev.pos);     // hitstop duck, then the slam
                    debris_on_bosses(ev.box);
                    break;
            }
        }
        destruction_events_.clear();
    }

    // ======================================================================
    //  phase 7: mission + Save the Cat beats
    // ======================================================================
    void update_mission(uint64_t t) {
        mission::MissionFacts f{};
        f.radio_interrupted = radio_interrupted_;
        f.heat_tier = heat_.tier();
        f.collateral = stats_.agents_killed;
        f.tick = t;
        f.members_destroyed = graph_.destroyed_count();
        f.members_required = 2;
        f.scanned = scanned_count();
        f.scanned_required = 4;
        f.scanned_all = (scanned_count() >= 4);
        f.objectives_done = mission_.done_count();
        f.mission_complete = mission_.completed();
        // WS-5: campaign facts (per-graph destruction, named targets, intel)
        f.per_graph = true;
        f.intel_collected = mission_intel_;
        f.interact = interact_now_;
        const auto& graphs = mission_.world().graphs;
        for (uint32_t g = 0; g < graphs.size() && f.graph_count < f.graphs.size(); ++g) {
            f.graphs[f.graph_count++] = {graphs[g], graph_.destroyed_in_graph(g)};
        }
        for (const NamedAgent& na : named_agents_) {
            if (f.target_count >= f.targets.size()) break;
            const auto* hp = world_.get<ecs::Health>(na.e);
            const auto* cp = world_.get<ecs::Corpse>(na.e);
            uint32_t v = 0;
            if (hp && hp->current <= 0.0f) v |= 1u;
            if (cp && (cp->cause == 3 || cp->cause == 4)) v |= 2u;
            f.targets[f.target_count++] = {na.name, v};
        }

        // Volumes are authored data now: query the compiled .gmb table.
        const uint32_t vol = mission_.volume_at(player_pos_.x, player_pos_.y, player_pos_.z);
        if (vol != 0xFFFFFFFFu) {
            f.in_volume = true;
            f.volume_id = vol;
        }
        facts_ = f;

        const size_t before = mission_.done_count();
        const auto now = mission_.tick(f);
        for (uint32_t idx : now) log_event("objective", mission_.objectives()[idx].name.c_str());
        if (mission_.done_count() != before && mission_.completed()) {
            log_event("mission", "MISSION COMPLETE - extraction reached");
        }

        // ---- 5-Act Save the Cat cutscene beats -------------------------------
        const uint32_t beat = mission_.active_beat(f);
        if (beat != active_beat_) {
            active_beat_ = beat;
            if (beat < mission_.beats().size()) {
                const auto& b = mission_.beats()[beat];
                char text[96];
                std::snprintf(text, sizeof text, "%u%% %s", b.pct, b.label.c_str());
                log_event("beat", text);
                ++stats_.beats_fired;
            }
        }
    }

    // ======================================================================
    //  phase 8: heat escalation waves (WS-3, six tiers / vision's units)
    // ======================================================================
    // Spawns one Grid agent. Every escalation unit goes through here so the
    // ECS layout, scratch init and squad bookkeeping are identical.
    ecs::Entity spawn_agent(ai::Role role, Vec3 p, uint8_t wave, uint16_t squad, float hp_max,
                            float armor_j, uint8_t plates, bool radio, Vec3 goal) {
        if (agent_count() >= kMaxDynamicAgents) return ecs::kNullEntity;
        const ecs::Entity e = world_.create();
        if (!e.valid() || e.index >= ai_scratch_.size()) return ecs::kNullEntity;
        const world::Hit support = geo_.raycast_vertical({p.x, p.y + 4.0f, p.z}, -1.0f, 10.0f);
        add_transform(e, {p.x, support.hit ? support.point.y : p.y, p.z});
        world_.add<ecs::Velocity>(e, {});
        ecs::Health h{};
        h.current = hp_max; h.max = hp_max; h.team = 1;
        h.plates = plates;
        h.armor_j = armor_j;
        world_.add<ecs::Health>(e, h);
        ecs::Perception per{};
        // they arrive briefed: the sector's last known position is their target
        const bool hot = threat_.phase == ai::aistate::Alert || threat_.phase == ai::aistate::Evasion;
        per.state = hot ? ai::aistate::Alert : ai::aistate::Searching;
        per.suspicion = hot ? 1.05f : 0.2f;
        per.witness = 1;
        per.radio_operator = radio ? 1 : 0;
        const Vec3 lkp = threat_.has_lkp ? threat_.lkp : goal;
        per.last_known_pos[0] = lkp.x; per.last_known_pos[1] = lkp.y; per.last_known_pos[2] = lkp.z;
        per.stimulus_pos[0] = lkp.x; per.stimulus_pos[1] = lkp.y; per.stimulus_pos[2] = lkp.z;
        per.facing = detmath::atan2(goal.x - p.x, goal.z - p.z);
        world_.add<ecs::Perception>(e, per);
        ecs::AgentState st{};
        st.role = static_cast<uint8_t>(role);
        st.squad = squad;
        st.wave = wave;
        st.is_atu = role == ai::Role::AtuElite ? 1 : 0;
        st.gadget_cd = 90 + static_cast<int32_t>(director_.units_spawned % 4u) * 45;   // staggered first throw
        world_.add<ecs::AgentState>(e, st);
        ai::AgentScratch& sc = ai_scratch_[e.index];
        sc = ai::AgentScratch{};
        for (uint32_t c = 0; c < ai::kConceptCount; ++c) { sc.steer_add[c] = 0.0f; sc.steer_mul[c] = 1.0f; }
        sc.steer_initialised = 1;
        sc.patrol[0] = goal;
        sc.patrol[1] = {goal.x + 3.0f, goal.y, goal.z + 1.5f, 0.0f};
        sc.patrol_count = 2;
        sc.last_pos = p;
        ++director_.units_spawned;
        return e;
    }

    [[nodiscard]] Vec3 lkp_or_player() const noexcept { return threat_.has_lkp ? threat_.lkp : player_pos_; }

    // A point `standoff` metres from `target`, on the side `from` approaches.
    [[nodiscard]] static Vec3 standoff_point(Vec3 from, Vec3 target, float standoff) noexcept {
        const float dx = from.x - target.x, dz = from.z - target.z;
        const float d = std::sqrt(dx * dx + dz * dz);
        if (d <= standoff || d < 1e-3f) return from;
        return {target.x + dx / d * standoff, 0.0f, target.z + dz / d * standoff, 0.0f};
    }

    [[nodiscard]] Vec3 portal_for(uint32_t tier) const noexcept {
        const uint32_t i = escalation::pick_portal(markers_.portals, player_pos_, tier);
        if (i == 0xFFFFFFFFu) return {nav_.min_x() + 2.0f, 0.0f, nav_.min_z() + 2.0f, 0.0f};
        return markers_.portals[i];
    }

    void deploy_wave(uint32_t tier) {
        using ai::Role;
        const Vec3 target = lkp_or_player();
        const Vec3 portal = portal_for(tier);
        const uint16_t squad = static_cast<uint16_t>(200 + tier * 10 + (director_.episodes % 10));
        char text[112];
        switch (tier) {
            case 1: {   // LOCAL SECURITY: re-task the nearest garrison patrol + dispatch a light patrol
                retask_nearest_patrol(target);
                for (uint32_t k = 0; k < esc_.t1_patrol_units; ++k) {
                    const Vec3 p{portal.x + static_cast<float>(k) * 1.2f, 0.0f, portal.z, 0.0f};
                    (void)spawn_agent(k == 0 ? Role::RadioOperator : Role::Guard, p, 1, squad, 100.0f, 0.0f, 0,
                                      k == 0, target);
                }
                std::snprintf(text, sizeof text, "T1 LOCAL SECURITY: patrol re-tasked, %u-man patrol dispatched",
                              esc_.t1_patrol_units);
                break;
            }
            case 2: {   // TACTICAL QRF: interceptor rushes the breach team to a drop point
                const uint32_t v = vehicles_.spawn(vehicles::VehicleType::Interceptor, portal,
                                                   detmath::atan2(target.x - portal.x, target.z - portal.z), 0.0f,
                                                   veh_table_);
                if (v != vehicles::kNoVehicle) {
                    vehicles_.role[v] = static_cast<uint8_t>(vehicles::VehicleRole::Qrf);
                    vehicles_.wave[v] = 2;
                    vehicles_.goal[v] = standoff_point(portal, target, 9.0f);
                    ++director_.vehicles_spawned;
                } else {
                    deploy_qrf_team(portal, target, squad);   // no slot: they come on foot
                }
                std::snprintf(text, sizeof text, "T2 TACTICAL QRF: interceptor inbound with a %u-man breach team",
                              esc_.t2_breachers);
                break;
            }
            case 3: {   // HEAVY STRIKE FORCE: armored SUVs to the roadblocks, vested riflemen deploy
                for (uint32_t k = 0; k < esc_.t3_suvs; ++k) {
                    const Vec3 dest = markers_.roadblocks.empty()
                                          ? standoff_point(portal, target, 14.0f)
                                          : markers_.roadblocks[k % markers_.roadblocks.size()];
                    // each SUV comes in on the road its roadblock sits on: the
                    // portal nearest the marker (the autopilot drives straight)
                    Vec3 from = portal_for(tier + k);
                    float best = 1.0e30f;
                    for (const Vec3& pt : markers_.portals) {
                        const float d = math::distance_xz(pt, dest);
                        if (d < best) { best = d; from = pt; }
                    }
                    const uint32_t v = vehicles_.spawn(vehicles::VehicleType::ArmoredSuv, from,
                                                       detmath::atan2(dest.x - from.x, dest.z - from.z), 0.0f,
                                                       veh_table_);
                    if (v == vehicles::kNoVehicle) continue;
                    vehicles_.role[v] = static_cast<uint8_t>(vehicles::VehicleRole::Roadblock);
                    vehicles_.wave[v] = 3;
                    vehicles_.goal[v] = dest;
                    ++director_.vehicles_spawned;
                }
                std::snprintf(text, sizeof text, "T3 HEAVY STRIKE FORCE: %u armored SUVs moving to roadblocks",
                              esc_.t3_suvs);
                break;
            }
            case 4: {   // RECON ROTORCRAFT: searchlight + sniper over the last known position
                const Vec3 p{portal.x, 6.0f, portal.z, 0.0f};
                const uint32_t v = vehicles_.spawn(vehicles::VehicleType::Apache, p, 0.0f, 0.0f, veh_table_);
                if (v != vehicles::kNoVehicle) {
                    vehicles_.role[v] = static_cast<uint8_t>(vehicles::VehicleRole::Recon);
                    vehicles_.wave[v] = 4;
                    vehicles_.goal[v] = target;
                    vehicles_.spot[v] = Vec3{target.x, 0.0f, target.z, 0.0f};
                    ++director_.vehicles_spawned;
                }
                std::snprintf(text, sizeof text, "T4 RECON ROTORCRAFT: searchlight and sniper over the sector");
                break;
            }
            case 5: {   // PMC SIEGE: 20 mm APC to a standoff, thermal hunters dismount
                const uint32_t v = vehicles_.spawn(vehicles::VehicleType::Apc, portal,
                                                   detmath::atan2(target.x - portal.x, target.z - portal.z), 0.0f,
                                                   veh_table_);
                if (v != vehicles::kNoVehicle) {
                    vehicles_.role[v] = static_cast<uint8_t>(vehicles::VehicleRole::Siege);
                    vehicles_.wave[v] = 5;
                    vehicles_.goal[v] = standoff_point(portal, target, esc_.t5_standoff_m);
                    ++director_.vehicles_spawned;
                } else {
                    deploy_thermal_team(portal, target, squad);
                }
                std::snprintf(text, sizeof text, "T5 PMC SIEGE: 20 mm APC and thermal hunters inbound");
                break;
            }
            default: {  // BLACK-SITE: gunship inserts the kill-squad, bombardment begins
                const Vec3 lz = markers_.lz.empty() ? standoff_point(portal, target, 12.0f) : markers_.lz[0];
                const Vec3 p{portal.x, 6.0f, portal.z, 0.0f};
                const uint32_t v = vehicles_.spawn(vehicles::VehicleType::Apache, p, 0.0f, 0.0f, veh_table_);
                if (v != vehicles::kNoVehicle) {
                    vehicles_.role[v] = static_cast<uint8_t>(vehicles::VehicleRole::Gunship);
                    vehicles_.wave[v] = 6;
                    vehicles_.goal[v] = lz;
                    ++director_.vehicles_spawned;
                } else {
                    deploy_kill_squad(lz, squad);
                }
                director_.bombard_cd = esc_.t6_bombard_interval_ticks;
                std::snprintf(text, sizeof text, "T6 BLACK-SITE: gunship inbound with a %u-strong Venom kill-squad",
                              heat_.weights().atu_squad_size);
                break;
            }
        }
        director_.wave_mask |= (1u << tier);
        director_.deploy_tick[tier] = static_cast<uint32_t>(clock_.tick);
        ++director_.waves_deployed;
        ++stats_.waves_deployed;
        log_event("heat", text);
    }

    void retask_nearest_patrol(Vec3 target) {
        // nearest live garrison agent's whole squad investigates the stimulus
        const auto& tf = world_.pool<ecs::Transform>();
        float best = 1.0e30f;
        uint16_t squad = 0xFFFF;
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            const auto* st = world_.get<ecs::AgentState>(e);
            const auto* hp = world_.get<ecs::Health>(e);
            if (!st || !hp || hp->current <= 0.0f || st->wave != 0) continue;
            const float d = math::distance_xz({tf.data[i].pos[0], 0.0f, tf.data[i].pos[2], 0.0f}, target);
            if (d < best) { best = d; squad = st->squad; }
        }
        if (squad == 0xFFFF) return;
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            auto* st = world_.get<ecs::AgentState>(e);
            auto* per = world_.get<ecs::Perception>(e);
            if (!st || !per || st->squad != squad) continue;
            per->stimulus_pos[0] = target.x; per->stimulus_pos[1] = target.y; per->stimulus_pos[2] = target.z;
            per->last_known_pos[0] = target.x; per->last_known_pos[1] = target.y; per->last_known_pos[2] = target.z;
            per->suspicion = std::max(per->suspicion, 0.45f);   // DETECTION: walk over and look
            per->witness = 1;
            ai::AgentScratch& sc = ai_scratch_[e.index];
            sc.steer_add[ai::C_INVESTIGATE] = std::max(sc.steer_add[ai::C_INVESTIGATE], 0.6f);
            sc.steer_add[ai::C_SEARCH] = std::max(sc.steer_add[ai::C_SEARCH], 0.4f);
        }
    }

    void deploy_qrf_team(Vec3 at, Vec3 target, uint16_t squad) {
        for (uint32_t k = 0; k < esc_.t2_breachers; ++k) {
            float s, c;
            detmath::sincos(static_cast<float>(k) * 1.5708f, s, c);
            const Vec3 p{at.x + s * 1.4f, 0.0f, at.z + c * 1.4f, 0.0f};
            (void)spawn_agent(ai::Role::Breacher, p, 2, squad, esc_.t2_breacher_hp, trauma_.plate_limb_j,
                              ballistics::kPlateLimb, k == 0, target);
        }
    }

    void deploy_rifle_team(Vec3 at, Vec3 target, uint16_t squad, uint32_t count) {
        for (uint32_t k = 0; k < count; ++k) {
            const float side = (k & 1u) ? 1.0f : -1.0f;
            const Vec3 p{at.x + side * 1.8f, 0.0f, at.z + static_cast<float>(k / 2u) * 1.2f, 0.0f};
            (void)spawn_agent(ai::Role::Rifleman, p, 3, squad, esc_.t3_rifleman_hp, esc_.t3_rifleman_armor_j,
                              ballistics::kPlateTorso, k == 0, target);
        }
    }

    void deploy_thermal_team(Vec3 at, Vec3 target, uint16_t squad) {
        for (uint32_t k = 0; k < esc_.t5_thermal_hunters; ++k) {
            const Vec3 p{at.x + (k ? 1.6f : -1.6f), 0.0f, at.z + 0.8f, 0.0f};
            (void)spawn_agent(ai::Role::ThermalHunter, p, 5, squad, esc_.t5_thermal_hp, trauma_.plate_torso_j,
                              static_cast<uint8_t>(ballistics::kPlateTorso | ballistics::kPlateHead), true, target);
        }
    }

    void deploy_kill_squad(Vec3 lz, uint16_t squad) {
        const uint32_t want = heat_.weights().atu_squad_size;
        uint32_t made = 0;
        for (uint32_t k = 0; k < want; ++k) {
            float s, c;
            detmath::sincos(static_cast<float>(k) * (6.2831853f / static_cast<float>(want > 0 ? want : 1)), s, c);
            const Vec3 p{lz.x + s * 1.6f, 0.0f, lz.z + c * 1.6f, 0.0f};
            const ecs::Entity e = spawn_agent(ai::Role::AtuElite, p, 6, squad, esc_.t6_killsquad_hp, 120.0f,
                                              static_cast<uint8_t>(ballistics::kPlateHead | ballistics::kPlateTorso |
                                                                   ballistics::kPlateLimb),
                                              true, lkp_or_player());
            if (!e.valid()) break;
            auto* per = world_.get<ecs::Perception>(e);
            if (per) { per->state = ai::aistate::Alert; per->suspicion = 1.2f; }
            ++made;
        }
        atu_spawn_count_ += made;
        stats_.atu_spawned += made;
        heat_.mark_atu_deployed();
        heat_.add(heat::Evidence::Alarm, 0.2f);
        log_event("atu", "6-STAR: Venom kill-squad on the ground (0.45x during Venom)");
    }

    // Wave director: one wave per tier per pursuit episode, in tier order.
    void step_director() {
        const uint32_t tier = heat_.tier();
        if (tier == 0) {
            if (director_.wave_mask != 0 && ++director_.calm_ticks >= esc_.episode_reset_ticks) {
                director_.wave_mask = 0;                 // episode over: the next pursuit starts fresh
                director_.calm_ticks = 0;
                ++director_.episodes;
                log_event("heat", "pursuit episode over - escalation waves stand down");
            }
        } else {
            director_.calm_ticks = 0;
        }
        // at most one new wave per tick, lowest first, so a jump straight to
        // tier 6 still rolls the waves out in order over consecutive ticks
        for (uint32_t t = 1; t <= tier && t <= 6; ++t) {
            if (!director_.deployed(t)) { deploy_wave(t); break; }
        }
        if (director_.deployed(6) && tier >= 6) {
            if (director_.bombard_cd > 0) director_.bombard_cd -= static_cast<int32_t>(world_steps_);
            if (director_.bombard_cd <= 0) {
                // creeping barrage onto the cover nearest her last known position
                const Vec3 lkp = lkp_or_player();
                Vec3 aim = lkp;
                float best = 1.0e30f;
                for (uint32_t b = 0; b < geo_.count(); ++b) {
                    if (!geo_.active(b) || !(geo_.box_flags(b) & (world::flags::Cover | world::flags::Destructible))) continue;
                    const Vec3 c = box_centre(geo_, b);
                    const float d = math::distance_xz(c, lkp);
                    if (d < best && d < 10.0f) { best = d; aim = {c.x, 0.0f, c.z, 0.0f}; }
                }
                if (strikes_.call(aim, esc_.t6_bombard_fuse_ticks)) log_event("bombard", "artillery strike called - impact in 2.5 s");
                director_.bombard_cd = esc_.t6_bombard_interval_ticks;
            }
        }
        // SEARCHING: backup patrols permanently replace eliminated sentries
        if (threat_.phase == ai::aistate::Searching && (clock_.tick % 120u) == 0u) replace_one_sentry();
    }

    void replace_one_sentry() {
        auto& hp = world_.pool<ecs::Health>();
        for (uint32_t k = 0; k < hp.count; ++k) {
            ecs::Health& h = hp.data[k];
            if (h.team != 1 || h.current > 0.0f || (h.flags & 0x01u)) continue;
            const ecs::Entity dead = hp.entity_at(k);
            const auto* st = world_.get<ecs::AgentState>(dead);
            if (!st || st->wave != 0) continue;            // only garrison sentries are replaced
            if (ai::is_boss(st->role)) continue;           // a dead boss stays dead (no second PHANTOM)
            h.flags = static_cast<uint8_t>(h.flags | 0x01u);
            const ai::AgentScratch route = ai_scratch_[dead.index];
            const Vec3 portal = portal_for(director_.replacements);
            const ecs::Entity e = spawn_agent(static_cast<ai::Role>(st->role), portal, 0, st->squad, 100.0f, 0.0f, 0,
                                              st->role == static_cast<uint8_t>(ai::Role::RadioOperator),
                                              route.patrol_count ? route.patrol[0] : portal);
            if (e.valid()) {
                ai::AgentScratch& sc = ai_scratch_[e.index];
                for (uint32_t w = 0; w < route.patrol_count && w < 4; ++w) sc.patrol[w] = route.patrol[w];
                sc.patrol_count = route.patrol_count ? route.patrol_count : sc.patrol_count;
                ++director_.replacements;
                log_event("heat", "SEARCHING: backup patrol replaces an eliminated sentry");
            }
            return;
        }
    }

    // Grid vehicle crews: autopilot goals, dismounts, searchlight, sniper,
    // autocannon. Called before the vehicle integrator each tick.
    void step_vehicle_crews() {
        searchlight_lit_ = false;
        const Vec3 lkp = lkp_or_player();
        const auto* php = world_.get<ecs::Health>(player_);
        const bool alive = php && php->current > 0.0f;
        for (uint32_t v = 0; v < vehicles::kMaxVehicles; ++v) {
            if (!vehicles_.active[v] || vehicles_.role[v] == 0 || vehicles_.health[v] <= 0.0f) continue;
            if (vehicles_.driver[v] != vehicles::kNoDriver) continue;      // hijacked: Kira's now
            const auto role = static_cast<vehicles::VehicleRole>(vehicles_.role[v]);
            const uint16_t squad = static_cast<uint16_t>(200 + vehicles_.wave[v] * 10 + v);
            switch (role) {
                case vehicles::VehicleRole::Qrf:
                    if (!vehicles_.deployed[v] && (vehicles_.arrived(v, 2.0f) || vehicles_.ai_timer[v] > 720)) {
                        vehicles_.deployed[v] = 1;
                        deploy_qrf_team(vehicles_.pos[v], lkp, squad);
                        log_event("heat", "QRF breach team dismounts");
                    }
                    break;
                case vehicles::VehicleRole::Roadblock:
                    if (!vehicles_.deployed[v] && (vehicles_.arrived(v, 2.0f) || vehicles_.ai_timer[v] > 900)) {
                        vehicles_.deployed[v] = 1;
                        // park across the lane: turn broadside to the line toward Kira
                        vehicles_.yaw[v] = detmath::wrap_pi(detmath::atan2(lkp.x - vehicles_.pos[v].x,
                                                                           lkp.z - vehicles_.pos[v].z) + 1.5708f);
                        vehicles_.goal[v] = vehicles_.pos[v];
                        deploy_rifle_team(vehicles_.pos[v], lkp, squad,
                                          (esc_.t3_riflemen + esc_.t3_suvs - 1) / std::max(1u, esc_.t3_suvs));
                        log_event("heat", "roadblock set - riflemen in ballistic vests deploy");
                    }
                    break;
                case vehicles::VehicleRole::Recon:
                    step_recon(v, lkp, alive);
                    break;
                case vehicles::VehicleRole::Siege:
                    if (!vehicles_.deployed[v] && (vehicles_.arrived(v, 2.0f) || vehicles_.ai_timer[v] > 900)) {
                        vehicles_.deployed[v] = 1;
                        deploy_thermal_team(vehicles_.pos[v], lkp, squad);
                        // pop smoke on arrival
                        smoke_at({vehicles_.pos[v].x + (lkp.x - vehicles_.pos[v].x) * 0.3f, 0.0f,
                                  vehicles_.pos[v].z + (lkp.z - vehicles_.pos[v].z) * 0.3f, 0.0f});
                        log_event("heat", "siege APC halts - thermal hunters dismount under smoke");
                    }
                    if (vehicles_.deployed[v]) {
                        vehicles_.goal[v] = standoff_point(vehicles_.pos[v], lkp, esc_.t5_standoff_m);
                        step_autocannon(v, alive);
                    }
                    break;
                case vehicles::VehicleRole::Gunship:
                    if (!vehicles_.deployed[v] && (vehicles_.arrived(v, 1.5f) || vehicles_.ai_timer[v] > 900)) {
                        vehicles_.deployed[v] = 1;
                        deploy_kill_squad({vehicles_.pos[v].x, 0.0f, vehicles_.pos[v].z, 0.0f}, squad);
                    }
                    if (vehicles_.deployed[v]) {
                        // circle the fight at a stand-off and keep the guns on her
                        orbit(v, lkp, 14.0f, 0.12f);
                        if (alive && vehicles_.cooldown[v] <= 0) fire_gunship(v);
                    }
                    break;
                default:
                    break;
            }
        }
    }

    // Deterministic orbit: angle from the integer tick.
    void orbit(uint32_t v, Vec3 centre, float radius, float rad_per_s) {
        const float ang = detmath::wrap_pi(static_cast<float>(clock_.tick % 3600u) * (rad_per_s / 60.0f) +
                                           static_cast<float>(v) * 1.3f);
        float s, c;
        detmath::sincos(ang, s, c);
        vehicles_.goal[v] = {centre.x + s * radius, 0.0f, centre.z + c * radius, 0.0f};
    }

    void step_recon(uint32_t v, Vec3 lkp, bool alive) {
        orbit(v, lkp, esc_.t4_orbit_radius_m, 0.35f);
        // the beam slews toward Kira if it can see her, else sweeps the LKP
        const Vec3 heli = vehicles_.pos[v];
        const Vec3 chest{player_pos_.x, player_pos_.y + 1.2f, player_pos_.z, 0.0f};
        const bool los = alive && !geo_.line_blocked({heli.x, heli.y - 0.6f, heli.z, 0.0f}, chest);
        Vec3 aim = lkp;
        if (los && math::distance_xz(heli, player_pos_) < 26.0f) aim = player_pos_;
        else {
            float s, c;
            detmath::sincos(detmath::wrap_pi(static_cast<float>(clock_.tick % 2400u) * 0.0157f), s, c);
            aim = {lkp.x + s * 3.0f, 0.0f, lkp.z + c * 3.0f, 0.0f};
        }
        Vec3& spot = vehicles_.spot[v];
        const float dx = aim.x - spot.x, dz = aim.z - spot.z;
        const float d = std::sqrt(dx * dx + dz * dz);
        const float step = esc_.t4_searchlight_slew_mps * (1.0f / 60.0f) * clock_.world_scale();
        if (d > step && d > 1e-4f) { spot.x += dx / d * step; spot.z += dz / d * step; }
        else { spot.x = aim.x; spot.z = aim.z; }
        const bool lit = los && math::distance_xz(spot, player_pos_) <= esc_.t4_searchlight_radius_m;
        if (lit) {
            searchlight_lit_ = true;
            vehicles_.lit_ticks[v] += static_cast<int32_t>(world_steps_);
            if (vehicles_.lit_ticks[v] >= esc_.t4_sniper_lock_ticks) {
                vehicles_.lit_ticks[v] = 0;
                fire_grid_round(v, WeaponId::Marksman762, {heli.x, heli.y - 0.4f, heli.z, 0.0f}, chest, 0.004f);
                ++stats_.sniper_shots;
                log_event("sniper", "recon sniper fires from the rotorcraft");
            }
        } else {
            vehicles_.lit_ticks[v] = std::max(0, vehicles_.lit_ticks[v] - static_cast<int32_t>(world_steps_));
        }
    }

    void step_autocannon(uint32_t v, bool alive) {
        if (!alive) return;
        const Vec3 muzzle{vehicles_.pos[v].x, vehicles_.pos[v].y + 2.4f, vehicles_.pos[v].z, 0.0f};
        const Vec3 chest{player_pos_.x, player_pos_.y + 1.1f, player_pos_.z, 0.0f};
        if (math::distance_xz(muzzle, chest) > 40.0f) return;
        if (vehicles_.burst[v] <= 0) {
            if (vehicles_.cooldown[v] > 0) return;
            // engage when she is in the open, or when only destructible cover
            // stands between: 20 mm HE goes straight through it
            const world::Hit h = geo_.raycast(muzzle, math::normalize(chest - muzzle), math::distance(muzzle, chest));
            const bool open = !h.hit;
            const bool soft = h.hit && (geo_.box_flags(h.box) & world::flags::Destructible);
            if (!open && !soft) return;
            vehicles_.burst[v] = esc_.t5_burst_rounds;
        }
        if (vehicles_.ai_timer[v] % std::max(1, esc_.t5_burst_gap_ticks) != 0) return;
        fire_grid_round(v, WeaponId::Autocannon20mm, muzzle, chest, 0.012f);
        ++stats_.autocannon_rounds;
        if (--vehicles_.burst[v] <= 0) vehicles_.cooldown[v] = esc_.t5_burst_cooldown_ticks;
    }

    void fire_gunship(uint32_t v) {
        const Vec3 muzzle{vehicles_.pos[v].x, vehicles_.pos[v].y - 0.6f, vehicles_.pos[v].z, 0.0f};
        const Vec3 chest{player_pos_.x, player_pos_.y + 1.1f, player_pos_.z, 0.0f};
        if (geo_.line_blocked(muzzle, chest)) return;
        if (math::distance(muzzle, chest) > 34.0f) return;
        fire_grid_round(v, WeaponId::Autocannon20mm, muzzle, chest, 0.02f);
        ++stats_.autocannon_rounds;
        vehicles_.cooldown[v] = 24;
    }

    // A Grid vehicle weapon fires one physical round at `aim` (counter-based
    // PCG jitter: deterministic and replayable).
    void fire_grid_round(uint32_t v, WeaponId wid, Vec3 muzzle, Vec3 aim, float spread) {
        const ballistics::WeaponSpec& spec = weapons_.get(wid);
        core::Pcg32 rng = core::make_stream(seed_, core::RngSystem::Ballistics,
                                            clock_.tick * 131ull + v * 17ull + 5ull);
        Vec3 dir = math::normalize(aim - muzzle);
        dir = math::normalize({dir.x + rng.next_range(-spread, spread), dir.y + rng.next_range(-spread, spread),
                               dir.z + rng.next_range(-spread, spread), 0.0f});
        const Vec3 vel{dir.x * spec.velocity_mps, dir.y * spec.velocity_mps, dir.z * spec.velocity_mps, 0.0f};
        (void)projectiles_.spawn(muzzle, vel, spec, 0xFFFFFFF0u + v, ballistics::Faction::Grid, wid);
        if (noise_strength_ < spec.loudness) { noise_pos_ = muzzle; noise_strength_ = spec.loudness; }
    }

    // ---- thrown ordnance, smoke and bombardment ---------------------------
    void smoke_at(Vec3 p) {
        uint32_t slot = 0;
        int32_t oldest = 1 << 30;
        for (uint32_t i = 0; i < ai::kMaxSmoke; ++i) {
            if (smoke_.cloud[i].ticks_left <= 0) { slot = i; oldest = -1; break; }
            if (smoke_.cloud[i].ticks_left < oldest) { oldest = smoke_.cloud[i].ticks_left; slot = i; }
        }
        smoke_.cloud[slot] = ai::SmokeCloud{{p.x, 1.0f, p.z, 0.0f}, esc_.t5_smoke_radius_m, esc_.t5_smoke_ticks, 0};
        ++stats_.smokes;
    }

    void handle_gadget_requests(const ai::AiOutcome& out) {
        for (uint32_t i = 0; i < out.gadget_count; ++i) {
            const ai::GadgetRequest& g = out.gadgets[i];
            const int32_t fuse = g.kind == ai::GadgetKind::Flashbang ? esc_.flash_fuse_ticks
                               : g.kind == ai::GadgetKind::Frag ? esc_.frag_fuse_ticks : 45;
            if (throwables_.spawn(g.kind, g.origin, g.target, fuse, g.entity, gravity_) != 0xFFFFFFFFu) {
                log_event("throw", g.kind == ai::GadgetKind::Flashbang ? "flashbang out"
                                 : g.kind == ai::GadgetKind::Frag ? "frag out" : "smoke out");
            }
        }
        if (out.breach_box != 0xFFFFFFFFu && out.breach_box < geo_.count() && geo_.active(out.breach_box)) {
            // thermal hunter's breaching charge: the wall is gone, the nav opens
            const Vec3 c = box_centre(geo_, out.breach_box);
            const uint32_t member = graph_.member_for_box(out.breach_box);
            destruction_events_.clear();
            if (member != world::kNoBox) {
                graph_.apply_energy(geo_, member, 1.0e6f, destruction_events_);
            } else {
                geo_.set_active(out.breach_box, false);
                destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, out.breach_box, c, 0.0f});
            }
            consume_destruction_events();
            ++stats_.wall_breaches;
            noise_pos_ = c; noise_strength_ = 1.0f;
            log_event("breach", "thermal hunters blow a wall to flank");
        }
    }

    // Radial blast from Grid ordnance (frags, bombardment): structure, Kira and
    // anyone else in the radius with a clear line take it.
    void grid_blast(Vec3 at, float radius, float joules, bool structural) {
        ++stats_.blasts;
        emit_sound(audio::Sound::Explosion, {at.x, at.y + 0.3f, at.z, 0.0f}, structural ? 1.4f : 1.0f);
        if (structural) {
            destruction_events_.clear();
            vehicles::blast_structure(graph_, geo_, at, joules, radius, destruction_events_);
            for (uint32_t b = 0; b < geo_.count(); ++b) {
                if (!geo_.active(b) || !(geo_.box_flags(b) & world::flags::Destructible)) continue;
                const Vec3 c = box_centre(geo_, b);
                if (math::distance_xz(c, at) > radius * 0.8f) continue;
                geo_.set_active(b, false);
                destruction_events_.push_back({destruction::EventKind::NavmeshInvalidate, 0, b, c, 0.0f});
            }
            consume_destruction_events();
        }
        const Vec3 core{at.x, at.y + 0.5f, at.z, 0.0f};
        auto exposure = [&](Vec3 p) {
            const float d = math::distance(core, {p.x, p.y + 1.0f, p.z, 0.0f});
            if (d > radius) return 0.0f;
            if (geo_.line_blocked(core, {p.x, p.y + 1.0f, p.z, 0.0f})) return 0.0f;
            const float f = 1.0f - d / radius;
            return f * f;
        };
        auto* php = world_.get<ecs::Health>(player_);
        if (php && php->current > 0.0f) {
            const float k = exposure(player_pos_);
            if (k > 0.0f) {
                ballistics::HitEvent ev{};
                ev.energy_j = joules * k * trauma_.blast_scale;
                ev.point = {player_pos_.x, player_pos_.y + 1.0f, player_pos_.z, 0.0f};
                apply_hit_to_player(ev);
            }
        }
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            auto* hp = world_.get<ecs::Health>(e);
            if (!hp || hp->team != 1 || hp->current <= 0.0f) continue;
            const float k = exposure({tf.data[i].pos[0], tf.data[i].pos[1], tf.data[i].pos[2], 0.0f});
            if (k <= 0.0f) continue;
            hp->current = std::max(0.0f, hp->current - joules * k * trauma_.blast_scale * agent_hp_per_j_);
            if (hp->current <= 0.0f) {
                ++stats_.agents_killed;
                ++stats_.friendly_fire_kills;
                mark_corpse(e, 2, 0);
                blast_push(e, at, ragdoll_blast_ns_ * k);
                if (ai::AgentAi::interrupt_radio(world_, e)) { ++stats_.radio_interrupts; ++radio_interrupted_; }
            }
        }
        spike_terror(at.x, at.z, radius * 2.0f, 1.2f);
        noise_pos_ = core; noise_strength_ = 1.0f;
    }

    void step_ordnance() {
        // smoke clouds age and thin out
        for (ai::SmokeCloud& s : smoke_.cloud) {
            if (s.ticks_left <= 0) continue;
            s.ticks_left -= static_cast<int32_t>(world_steps_);
            s.age += static_cast<int32_t>(world_steps_);
        }
        const float wdt = (1.0f / 60.0f) * clock_.world_scale();
        (void)throwables_.step(geo_, wdt, world_steps_, gravity_);
        for (uint32_t i = 0; i < escalation::kMaxThrowables; ++i) {
            if (throwables_.kind[i] == 0 || throwables_.fuse[i] > 0) continue;
            const Vec3 at = throwables_.pos[i];
            const auto kind = static_cast<ai::GadgetKind>(throwables_.kind[i]);
            throwables_.free_slot(i);
            if (kind == ai::GadgetKind::Flashbang) {
                ++stats_.flashbangs;
                const Vec3 head{player_pos_.x, player_pos_.y + 1.6f, player_pos_.z, 0.0f};
                const float d = math::distance(at, head);
                if (d < esc_.flash_radius_m && !geo_.line_blocked({at.x, at.y + 0.2f, at.z, 0.0f}, head)) {
                    // full whiteout at point blank, fading with distance
                    const float k = 1.0f - d / esc_.flash_radius_m;
                    player_flash_ = std::max(player_flash_, std::min(1.0f, 0.35f + 0.65f * k));
                    log_event("flash", "FLASHBANG - Kira blinded");
                }
                spike_terror(at.x, at.z, 4.0f, 0.8f);       // it rattles Grid too
                emit_sound(audio::Sound::Flashbang, {at.x, at.y + 0.3f, at.z, 0.0f});
                noise_pos_ = at; noise_strength_ = 1.0f;
            } else if (kind == ai::GadgetKind::Frag) {
                ++stats_.frags;
                grid_blast(at, esc_.frag_radius_m, esc_.frag_j, false);
                log_event("blast", "frag grenade detonated");
            } else {
                smoke_at(at);
            }
        }
        for (uint32_t i = 0; i < escalation::kMaxStrikes; ++i) {
            if (strikes_.fuse[i] <= 0) continue;
            strikes_.fuse[i] -= static_cast<int32_t>(world_steps_);
            if (strikes_.fuse[i] > 0) continue;
            strikes_.fuse[i] = 0;
            ++strikes_.impacts;
            ++stats_.bombard_impacts;
            grid_blast(strikes_.pos[i], esc_.t6_bombard_radius_m, esc_.t6_bombard_j, true);
            log_event("bombard", "artillery impact - cover levelled");
        }
        // flash blindness fades over flash_seconds on Kira's clock
        if (player_flash_ > 0.0f) {
            const float pdt = (1.0f / 60.0f) * clock_.player_scale();
            player_flash_ = std::max(0.0f, player_flash_ - pdt / std::max(0.1f, esc_.flash_seconds));
        }
    }

    // ---- EXTRADITED / CUSTODY LOCK ----------------------------------------
    [[nodiscard]] uint32_t grid_units_within(Vec3 p, float r) const noexcept {
        uint32_t n = 0;
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            const auto* st = world_.get<ecs::AgentState>(e);
            const auto* hp = world_.get<ecs::Health>(e);
            if (!st || !hp || hp->current <= 0.0f) continue;
            if (st->wave == 0 && !st->is_atu) continue;     // law-enforcement response units only
            if (math::distance_xz({tf.data[i].pos[0], 0.0f, tf.data[i].pos[2], 0.0f}, p) <= r) ++n;
        }
        return n;
    }

    void check_custody() {
        if (custody_ticks_ > 0) return;
        auto* php = world_.get<ecs::Health>(player_);
        if (!php) return;
        uint8_t cause = 0;
        if (php->current <= 0.0f && heat_.tier() >= esc_.custody_min_tier) cause = 1;
        else if (php->current > 0.0f && php->current <= esc_.custody_hp &&
                 grid_units_within(player_pos_, esc_.custody_radius_m) >= esc_.custody_units) cause = 2;
        if (!cause) return;
        last_arrest_ = escalation::build_report(charges_, heat_, stats_.agents_killed, stats_.grid_units_killed,
                                                graph_.destroyed_count(), stats_.alarms_raised, clock_.tick, cause,
                                                checkpoint_count_);
        custody_ticks_ = esc_.custody_display_ticks;
        ++custody_count_;
        ++stats_.custody_events;
        log_event("custody", cause == 1 ? "EXTRADITED - Kira taken into custody (downed at high heat)"
                                        : "CUSTODY LOCK - Kira surrounded and taken alive");
    }

    // Snapshot of the whole simulation at a canonical stealth checkpoint.
    void take_checkpoint() {
        std::vector<TraceSample> tr;
        std::vector<TraceEvent> te;
        tr.swap(trace_);
        te.swap(trace_events_);
        std::shared_ptr<const Simulation> keep = checkpoint_;
        checkpoint_.reset();
        auto snap = std::make_shared<Simulation>(*this);
        checkpoint_ = std::move(snap);
        tr.swap(trace_);
        te.swap(trace_events_);
        (void)keep;
        ++checkpoint_count_;
        ++stats_.checkpoints;
    }

    void restore_checkpoint() {
        if (!checkpoint_) return;
        const std::shared_ptr<const Simulation> cp = checkpoint_;
        // What survives the reset: telemetry, the clock (ticks never rewind,
        // so replays and traces stay monotonic), and the arrest record.
        std::vector<TraceSample> tr;
        std::vector<TraceEvent> te;
        tr.swap(trace_);
        te.swap(trace_events_);
        const SimStats stats = stats_;
        const time::TimeGroups clock = clock_;
        const escalation::ArrestReport arrest = last_arrest_;
        const uint32_t custody = custody_count_;
        const uint32_t checkpoints = checkpoint_count_;
        const bool trace_on = trace_enabled_;
        const uint32_t stride = trace_stride_, logits = logits_every_;
        *this = *cp;
        checkpoint_ = cp;
        trace_.swap(tr);
        trace_events_.swap(te);
        stats_ = stats;
        clock_ = clock;
        clock_.venom_active_mask = 0;
        last_arrest_ = arrest;
        custody_count_ = custody;
        checkpoint_count_ = checkpoints;
        trace_enabled_ = trace_on;
        trace_stride_ = stride;
        logits_every_ = logits;
        custody_ticks_ = 0;
        ++stats_.checkpoint_restores;
        log_event("checkpoint", "reset to the last stealth checkpoint");
    }

    // ======================================================================
    //  phase 9: telemetry
    // ======================================================================
    void record_trace(uint64_t t) {
        uint32_t alerted = 0;
        uint32_t radio_active = 0;
        const auto& tf = world_.pool<ecs::Transform>();
        for (uint32_t i = 0; i < tf.count; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            const auto* per = world_.get<ecs::Perception>(e);
            if (!per) continue;
            if (per->state == ai::aistate::Alert) ++alerted;
            if (per->radio_timer_ticks > 0) ++radio_active;
        }
        alerted_now_ = alerted > 0;
        if (trace_enabled_) cue_backlog_.insert(cue_backlog_.end(), cues_.begin(), cues_.end());
        if (!trace_enabled_ || (t % trace_stride_) != 0) return;

        TraceSample s{};
        s.tick = t;
        s.player = player_pos_;
        s.player_light = player_light_;
        s.venom_meter = venom_meter_;
        s.neural_debt = neural_debt_;
        s.heat_tier = heat_.tier();
        s.heat_score = heat_.score();
        for (uint32_t i = 0; i < 7; ++i) {
            s.evidence[i] = heat_.evidence(static_cast<heat::Evidence>(i));
        }
        s.alarm = alarm_;
        s.radio_active = radio_active;
        s.destroyed_members = graph_.destroyed_count();
        s.objectives_done = mission_.done_count();
        s.objectives_total = static_cast<uint32_t>(mission_.objectives().size());
        s.active_beat = active_beat_;
        s.left_weapon = static_cast<uint8_t>(left_weapon_);
        s.right_weapon = static_cast<uint8_t>(right_weapon_);
        s.mounted = player_vehicle_;
        s.hp = player_health();
        s.overcharge = player_overcharge();
        s.atu_count = atu_count();
        s.logits_valid = ((t / trace_stride_) % logits_every_) == 0;
        s.phase = threat_.phase;
        s.alert_timer = threat_.alert_timer;
        s.evasion_timer = threat_.evasion_timer;
        s.flash = player_flash_;
        s.custody_ticks = custody_ticks_;
        s.wave_mask = director_.wave_mask;
        s.recoil_pitch = recoil_.pitch.x;
        s.recoil_yaw = recoil_.yaw.x;
        s.recoil_fov = recoil_.fov.x;
        s.recoil_kick = recoil_.kick.x;
        s.grapple_mode = grapple_.mode;
        s.grapple_hazard = grapple_.hazard;
        s.grapple_ticks = grapple_.ticks_left;
        s.hp_max = player_health_max();
        s.regen_lock = regen_lock_ticks_;
        s.winters_mask = winters_mask_;
        fill_trace_cues(s);
        {
            const auto& ip = world_.pool<ecs::IntelItem>();
            for (uint32_t k = 0; k < ip.count && s.intel_count < 12; ++k) {
                if (ip.data[k].collected) continue;
                const auto* itf = world_.get<ecs::Transform>(ip.entity_at(k));
                if (!itf) continue;
                float* o = s.intel[s.intel_count++];
                o[0] = itf->pos[0]; o[1] = itf->pos[1]; o[2] = itf->pos[2];
                o[3] = static_cast<float>(ip.data[k].file_id);
            }
        }
        for (uint32_t i = 0; i < escalation::kMaxThrowables && s.throw_count < 8; ++i) {
            if (!throwables_.kind[i]) continue;
            float* o = s.throws[s.throw_count++];
            o[0] = throwables_.pos[i].x; o[1] = throwables_.pos[i].y; o[2] = throwables_.pos[i].z;
            o[3] = static_cast<float>(throwables_.kind[i]);
        }
        for (const ai::SmokeCloud& sm : smoke_.cloud) {
            if (sm.ticks_left <= 0 || s.smoke_count >= 4) continue;
            float* o = s.smokes[s.smoke_count++];
            o[0] = sm.c.x; o[1] = sm.c.z; o[2] = smoke_.radius_of(sm); o[3] = 0.0f;
        }
        for (uint32_t i = 0; i < escalation::kMaxStrikes && s.strike_count < 4; ++i) {
            if (strikes_.fuse[i] <= 0) continue;
            float* o = s.strikes[s.strike_count++];
            o[0] = strikes_.pos[i].x; o[1] = strikes_.pos[i].z; o[2] = esc_.t6_bombard_radius_m;
            o[3] = static_cast<float>(strikes_.fuse[i]);
        }

        for (uint32_t i = 0; i < tf.count && s.agent_count < kMaxTraceAgents; ++i) {
            const ecs::Entity e = tf.entity_at(i);
            const auto* per = world_.get<ecs::Perception>(e);
            const auto* st = world_.get<ecs::AgentState>(e);
            const auto* hp = world_.get<ecs::Health>(e);
            if (!per || !st || !hp) continue;
            TraceAgent& a = s.agents[s.agent_count++];
            a.x = tf.data[i].pos[0];
            a.y = tf.data[i].pos[1];
            a.z = tf.data[i].pos[2];
            a.state = per->state;
            a.suspicion = per->suspicion;
            a.hp = hp->current;
            a.role = st->role;
            a.is_atu = st->is_atu;
            a.counter_venom = st->counter_venom;
            a.wave = st->wave;
            a.facing = per->facing;
            if (const auto* cp = world_.get<ecs::Corpse>(e)) { a.cause = cp->cause; a.lowered = cp->lowered; }
            a.grappled = (hp->flags & kFlagGrappled) ? 1 : 0;
            a.team = hp->team;
            a.camo = (hp->flags & ai::kFlagCamo) ? 1 : 0;
            a.plates = hp->plates;
            if (const auto* bs = world_.get<ecs::Boss>(e)) a.boss = bs->kind;
            const auto& sc = ai_scratch_[e.index];
            a.concept_id = sc.concept_id;
            if (s.logits_valid) {
                for (uint32_t c = 0; c < ai::kConceptCount; ++c) a.logits[c] = sc.logits[c];
            }
        }

        for (uint32_t v = 0; v < vehicles::kMaxVehicles && s.vehicle_count < kMaxTraceVehicles; ++v) {
            if (!vehicles_.active[v]) continue;
            TraceVehicle& tv = s.vehicles[s.vehicle_count++];
            tv.type = vehicles_.type[v];
            tv.x = vehicles_.pos[v].x;
            tv.y = vehicles_.pos[v].y;
            tv.z = vehicles_.pos[v].z;
            tv.yaw = vehicles_.yaw[v];
            tv.health = vehicles_.health[v];
            tv.occupied = (vehicles_.driver[v] != vehicles::kNoDriver || player_vehicle_ == v) ? 1 : 0;
            tv.role = vehicles_.role[v];
            tv.spot_x = vehicles_.spot[v].x;
            tv.spot_z = vehicles_.spot[v].z;
            tv.lit = (vehicles_.role[v] == static_cast<uint8_t>(vehicles::VehicleRole::Recon) && searchlight_lit_) ? 1 : 0;
        }

        for (uint32_t p = 0; p < ballistics::kMaxProjectiles && s.shell_count < kMaxTraceShells; ++p) {
            if (!projectiles_.active[p]) continue;
            TraceShell& ts = s.shells[s.shell_count++];
            ts.x = projectiles_.pos[p].x;
            ts.y = projectiles_.pos[p].y;
            ts.z = projectiles_.pos[p].z;
            ts.weapon = projectiles_.weapon[p];
            ts.faction = projectiles_.faction[p];
        }

        for (uint32_t b = 0; b < geo_.count() && s.destroyed_box_count < 16; ++b) {
            if (!geo_.active(b)) s.destroyed_boxes[s.destroyed_box_count++] = b;
        }
        trace_.push_back(s);
    }

    void raise_alarm(uint32_t count) {
        if (!alarm_) {
            alarm_ = true;
            ++stats_.alarms_raised;
            log_event("alarm", "SECTOR ALARM RAISED - radio call completed");
        }
        heat_.add(heat::Evidence::Alarm, static_cast<float>(count));
    }

    // ======================================================================
    //  state
    // ======================================================================
    core::Config own_cfg_{};                          // core tunables + merged armoury
    uint64_t seed_ = 0;
    uint32_t subticks_per_tick_ = 1000;

    ecs::World             world_{};
    world::GeometryWorld   geo_{};
    nav::NavGrid           nav_{};
    destruction::StructuralGraph graph_{};
    mission::MissionRuntime mission_{};
    mission::MissionFacts  facts_{};
    ai::ConceptBrain       brain_{};
    ai::AiContext          ai_ctx_{};
    physics::MoveParams    move_{};
    time::TimeGroups       clock_{};
    std::vector<ai::AgentScratch> ai_scratch_;

    // M2 systems
    ballistics::WeaponTable  weapons_{};
    ballistics::TraumaTuning trauma_{};
    ballistics::ProjectilePool projectiles_{};
    std::vector<ballistics::HitEvent> hits_{};
    float material_cost_[5] = {20.0f, 80.0f, 350.0f, 1200.0f, 1.0e9f};
    vehicles::VehicleTable veh_table_{};
    vehicles::VehiclePool  vehicles_{};
    heat::HeatLadder       heat_{};
    // WS-3: threat matrix, escalation waves, ordnance, custody
    escalation::Tuning       esc_{};
    escalation::ChargeSheet  charges_{};
    escalation::Markers      markers_{};
    escalation::SectorThreat threat_{};
    escalation::Director     director_{};
    escalation::Throwables   throwables_{};
    escalation::Strikes      strikes_{};
    ai::SmokeField           smoke_{};
    escalation::ArrestReport last_arrest_{};
    std::shared_ptr<const Simulation> checkpoint_{};   // whole-sim snapshot (never hashed)
    int32_t  custody_ticks_ = 0;
    uint32_t custody_count_ = 0;
    uint32_t checkpoint_count_ = 0;
    uint32_t checkpoint_done_ = 0;
    float    player_flash_ = 0.0f;
    bool     searchlight_lit_ = false;
    uint32_t world_steps_ = 1;
    uint32_t world_subtick_delta_ = 1000;
    uint32_t elite_steps_ = 1;
    uint64_t elite_sub_num_ = 0;
    uint64_t elite_subticks_ = 0;

    ecs::Entity player_ = ecs::kNullEntity;
    Vec3 player_pos_{};
    float player_light_ = 0.3f;
    float player_speed_ = 0.0f;
    WeaponId left_weapon_ = WeaponId::Suppressed9mm;
    WeaponId right_weapon_ = WeaponId::Breacher12ga;
    int32_t fire_cd_left_ = 0;
    int32_t fire_cd_right_ = 0;
    uint32_t player_vehicle_ = vehicles::kNoVehicle;
    uint32_t atu_spawn_count_ = 0;

    float gravity_ = 22.0f;
    float walk_speed_ = 4.4f, sprint_speed_ = 7.2f, crouch_speed_ = 2.1f;
    float venom_impact_ = 1.75f, venom_drain_ = 0.35f, neural_debt_rate_ = 0.05f, venom_min_trigger_ = 0.20f;
    float player_hp_per_j_ = 0.02f;      // damage.player_hp_per_joule
    float agent_hp_per_j_  = 0.02f;      // damage.agent_hp_per_joule
    float agent_spread_rad_ = 3.5f * 0.01745329252f;   // ai.fire_spread_deg
    float agent_accuracy_ = 0.30f;                     // ai.accuracy
    float agent_wild_arc_ = 0.16f;                     // ai.miss_arc_rad
    float venom_meter_ = 1.0f, neural_debt_ = 0.0f;
    bool  venom_forced_ = false;

    // --- WS-4: CQC, recoil, ragdoll, Venom surge / regen ---------------------
    cqc::Tuning cqc_{};
    cqc::Grapple grapple_{};
    float cqc_exec_loudness_ = 0.45f;
    recoil::Tuning recoil_tune_{};
    recoil::State recoil_{};
    float ragdoll_mult_ = 30.0f, ragdoll_mass_ = 80.0f, ragdoll_max_mps_ = 14.0f, ragdoll_min_mps_ = 2.5f;
    float ragdoll_venom_mul_ = 2.5f, ragdoll_lift_ = 0.22f, ragdoll_friction_ = 14.0f;
    float ragdoll_struct_k_ = 0.1f, ragdoll_blast_ns_ = 20.0f;
    float venom_surge_hp_ = 200.0f, base_hp_max_ = 100.0f, regen_hp_per_s_ = 6.0f;
    int32_t regen_delay_ticks_ = 300, venom_regen_lock_ticks_ = 480, regen_lock_ticks_ = 0;
    uint64_t last_player_hit_tick_ = 0;

    bool     alarm_ = false;
    uint32_t radio_interrupted_ = 0;
    bool     alerted_now_ = false;
    uint32_t weapon_cooldown_ = 0;
    uint32_t jammer_ticks_ = 0;
    float    noise_strength_ = 0.0f;
    Vec3     noise_pos_{};
    uint32_t occlusion_generation_ = 0;
    uint32_t light_probe_generation_ = 0;
    uint32_t active_beat_ = 0xFFFFFFFFu;

    float steer_add_[ai::kConceptCount]{};
    float steer_mul_[ai::kConceptCount]{};

    std::vector<destruction::DestructEvent> destruction_events_;
    std::vector<TraceSample> trace_;
    std::vector<TraceEvent> trace_events_;
    bool trace_enabled_ = true;
    uint32_t trace_stride_ = 2;
    uint32_t logits_every_ = 4;

    SimStats stats_{};

    // WS-5: names from the mission data (boxes, structural members, agents)
    std::vector<NamedBox> box_names_;
    std::vector<NamedAgent> named_agents_;
    intel::WintersFiles files_{};
    uint16_t winters_mask_ = 0;
    uint32_t mission_intel_ = 0;
    bool kit_gated_ = false;
    WeaponId kit_left_req_ = WeaponId::Suppressed9mm, kit_right_req_ = WeaponId::Breacher12ga;
    bool interact_now_ = false;
    BossTuning boss_{};
    std::vector<TrapState> trap_state_;
    bool sheriff_arrest_ = false;
    std::array<uint8_t, destruction::kMaxMembers> scanned_{};

    // WS-6: acoustics (presentation only: never read by gameplay, not hashed)
    audio::Acoustics acoustics_{};
    audio::Hitstop hitstop_{};
    std::vector<audio::Cue> cues_;            // emitted this tick
    std::vector<audio::Cue> cue_backlog_;     // since the last trace sample
    int32_t heartbeat_cd_ = 0;
    // WS-7: the dev console's switches (timescale lives in clock_)
    struct DevState {
        uint8_t  god = 0, venom_inf = 0, noclip = 0, venom_pending = 0;
        uint32_t commands = 0;          // applied so far; 0 keeps the hash unchanged
    };
    DevState dev_{};
    // Grid belief map (ai/bayesian_ace_evaluator.hpp): saved, never hashed
    ai::BeliefGrid belief_{};
    // Everything above is the persistent state of a run, in declaration order
    // (.gsav, src/sim/save_state.hpp); gate 26 fails if a member is missing.
    GF_SAVE_FIELDS(
        own_cfg_, seed_, subticks_per_tick_, world_, geo_, nav_, graph_, mission_, facts_, brain_, ai_ctx_,
        move_, clock_, ai_scratch_, weapons_, trauma_, projectiles_, hits_, material_cost_, veh_table_,
        vehicles_, heat_, esc_, charges_, markers_, threat_, director_, throwables_, strikes_, smoke_,
        last_arrest_, checkpoint_, custody_ticks_, custody_count_, checkpoint_count_, checkpoint_done_,
        player_flash_, searchlight_lit_, world_steps_, world_subtick_delta_, elite_steps_, elite_sub_num_,
        elite_subticks_, player_, player_pos_, player_light_, player_speed_, left_weapon_, right_weapon_,
        fire_cd_left_, fire_cd_right_, player_vehicle_, atu_spawn_count_, gravity_, walk_speed_,
        sprint_speed_, crouch_speed_, venom_impact_, venom_drain_, neural_debt_rate_, venom_min_trigger_,
        player_hp_per_j_, agent_hp_per_j_, agent_spread_rad_, agent_accuracy_, agent_wild_arc_, venom_meter_,
        neural_debt_, venom_forced_, cqc_, grapple_, cqc_exec_loudness_, recoil_tune_, recoil_,
        ragdoll_mult_, ragdoll_mass_, ragdoll_max_mps_, ragdoll_min_mps_, ragdoll_venom_mul_, ragdoll_lift_,
        ragdoll_friction_, ragdoll_struct_k_, ragdoll_blast_ns_, venom_surge_hp_, base_hp_max_,
        regen_hp_per_s_, regen_delay_ticks_, venom_regen_lock_ticks_, regen_lock_ticks_,
        last_player_hit_tick_, alarm_, radio_interrupted_, alerted_now_, weapon_cooldown_, jammer_ticks_,
        noise_strength_, noise_pos_, occlusion_generation_, light_probe_generation_, active_beat_,
        steer_add_, steer_mul_, destruction_events_, trace_, trace_events_, trace_enabled_, trace_stride_,
        logits_every_, stats_, box_names_, named_agents_, files_, winters_mask_, mission_intel_, kit_gated_,
        kit_left_req_, kit_right_req_, interact_now_, boss_, trap_state_, sheriff_arrest_, scanned_,
        acoustics_, hitstop_, cues_, cue_backlog_, heartbeat_cd_, dev_, belief_)
};

} // namespace gridfall::sim
