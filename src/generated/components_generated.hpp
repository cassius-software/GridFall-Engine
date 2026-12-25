// =========================================================================
// GENERATED FILE - DO NOT EDIT. Produced by tools/gridc from
//   content/schema/components.ecs
// Regenerate:  python3 tools/gridc/gridc.py codegen --schema ... --out ...
// =========================================================================
#pragma once

#include <cstddef>
#include <cstdint>
#include <iterator>

namespace gridfall::ecs {

struct alignas(16) Transform {
    float pos[4]{};
    float rot[4]{};
    float scale[4]{};
};
static_assert(sizeof(Transform) % alignof(Transform) == 0, "Transform layout");

struct alignas(16) Velocity {
    float vel[4]{};
};
static_assert(sizeof(Velocity) % alignof(Velocity) == 0, "Velocity layout");

struct alignas(4) Health {
    float current = 0;
    float max = 0;
    float overcharge = 0;
    float armor_j = 0;
    uint8_t plates = 0;
    uint8_t team = 0;
    uint8_t flags = 0;
};
static_assert(sizeof(Health) % alignof(Health) == 0, "Health layout");

struct alignas(16) Perception {
    float suspicion = 0;
    float confidence = 0;
    float last_known_pos[4]{};
    uint8_t state = 0;
    uint8_t radio_operator = 0;
    int32_t radio_timer_ticks = 0;
    uint8_t witness = 0;
    float facing = 0;
    float stimulus_pos[4]{};
    uint8_t contact = 0;
};
static_assert(sizeof(Perception) % alignof(Perception) == 0, "Perception layout");

struct alignas(4) AgentState {
    uint8_t role = 0;
    uint16_t squad = 0;
    uint32_t target_index = 0;
    uint32_t stuck_ticks = 0;
    uint32_t path_len = 0;
    int32_t fire_cd = 0;
    uint8_t counter_venom = 0;
    uint8_t is_atu = 0;
    uint8_t wave = 0;
    int32_t gadget_cd = 0;
};
static_assert(sizeof(AgentState) % alignof(AgentState) == 0, "AgentState layout");

struct alignas(4) PlayerState {
    int32_t venom_ticks_remaining = 0;
    float neural_debt = 0;
    uint8_t heat_tier = 0;
    uint8_t disguise_tier = 0;
    uint8_t crouched = 0;
    uint8_t sprinting = 0;
    uint8_t left_weapon = 0;
    uint8_t right_weapon = 0;
    int32_t fire_cd_left = 0;
    int32_t fire_cd_right = 0;
    uint32_t mounted_vehicle = 0;
    uint32_t trauma_events = 0;
};
static_assert(sizeof(PlayerState) % alignof(PlayerState) == 0, "PlayerState layout");

struct alignas(16) Corpse {
    float vel[4]{};
    int32_t ticks = 0;
    uint32_t severed_lo = 0;
    uint32_t severed_hi = 0;
    uint16_t impacts = 0;
    uint8_t cause = 0;
    uint8_t lowered = 0;
};
static_assert(sizeof(Corpse) % alignof(Corpse) == 0, "Corpse layout");

struct alignas(4) IntelItem {
    uint16_t file_id = 0;
    uint8_t unlock_type = 0;
    uint8_t unlock_id = 0;
    uint8_t collected = 0;
};
static_assert(sizeof(IntelItem) % alignof(IntelItem) == 0, "IntelItem layout");

struct alignas(4) Boss {
    uint8_t kind = 0;
    uint8_t camo = 0;
    uint8_t alerted = 0;
    uint8_t stripped = 0;
    int32_t reveal_ticks = 0;
    int32_t strike_cd = 0;
};
static_assert(sizeof(Boss) % alignof(Boss) == 0, "Boss layout");

struct FieldMeta { const char* name; const char* type; uint32_t offset; uint32_t elem_size; uint32_t elem_count; };
struct ComponentMeta {
    const char* name;
    uint32_t size;
    uint32_t align;
    uint32_t field_count;
    const FieldMeta* fields;
};

inline constexpr FieldMeta kTransformFields[] = {
    {"pos", "vec3", uint32_t(offsetof(Transform, pos)), 4, 4},
    {"rot", "quat", uint32_t(offsetof(Transform, rot)), 4, 4},
    {"scale", "vec3", uint32_t(offsetof(Transform, scale)), 4, 4},
};
inline constexpr FieldMeta kVelocityFields[] = {
    {"vel", "vec3", uint32_t(offsetof(Velocity, vel)), 4, 4},
};
inline constexpr FieldMeta kHealthFields[] = {
    {"current", "f32", uint32_t(offsetof(Health, current)), 4, 1},
    {"max", "f32", uint32_t(offsetof(Health, max)), 4, 1},
    {"overcharge", "f32", uint32_t(offsetof(Health, overcharge)), 4, 1},
    {"armor_j", "f32", uint32_t(offsetof(Health, armor_j)), 4, 1},
    {"plates", "u8", uint32_t(offsetof(Health, plates)), 1, 1},
    {"team", "u8", uint32_t(offsetof(Health, team)), 1, 1},
    {"flags", "u8", uint32_t(offsetof(Health, flags)), 1, 1},
};
inline constexpr FieldMeta kPerceptionFields[] = {
    {"suspicion", "f32", uint32_t(offsetof(Perception, suspicion)), 4, 1},
    {"confidence", "f32", uint32_t(offsetof(Perception, confidence)), 4, 1},
    {"last_known_pos", "vec3", uint32_t(offsetof(Perception, last_known_pos)), 4, 4},
    {"state", "u8", uint32_t(offsetof(Perception, state)), 1, 1},
    {"radio_operator", "u8", uint32_t(offsetof(Perception, radio_operator)), 1, 1},
    {"radio_timer_ticks", "i32", uint32_t(offsetof(Perception, radio_timer_ticks)), 4, 1},
    {"witness", "u8", uint32_t(offsetof(Perception, witness)), 1, 1},
    {"facing", "f32", uint32_t(offsetof(Perception, facing)), 4, 1},
    {"stimulus_pos", "vec3", uint32_t(offsetof(Perception, stimulus_pos)), 4, 4},
    {"contact", "u8", uint32_t(offsetof(Perception, contact)), 1, 1},
};
inline constexpr FieldMeta kAgentStateFields[] = {
    {"role", "u8", uint32_t(offsetof(AgentState, role)), 1, 1},
    {"squad", "u16", uint32_t(offsetof(AgentState, squad)), 2, 1},
    {"target_index", "u32", uint32_t(offsetof(AgentState, target_index)), 4, 1},
    {"stuck_ticks", "u32", uint32_t(offsetof(AgentState, stuck_ticks)), 4, 1},
    {"path_len", "u32", uint32_t(offsetof(AgentState, path_len)), 4, 1},
    {"fire_cd", "i32", uint32_t(offsetof(AgentState, fire_cd)), 4, 1},
    {"counter_venom", "u8", uint32_t(offsetof(AgentState, counter_venom)), 1, 1},
    {"is_atu", "u8", uint32_t(offsetof(AgentState, is_atu)), 1, 1},
    {"wave", "u8", uint32_t(offsetof(AgentState, wave)), 1, 1},
    {"gadget_cd", "i32", uint32_t(offsetof(AgentState, gadget_cd)), 4, 1},
};
inline constexpr FieldMeta kPlayerStateFields[] = {
    {"venom_ticks_remaining", "i32", uint32_t(offsetof(PlayerState, venom_ticks_remaining)), 4, 1},
    {"neural_debt", "f32", uint32_t(offsetof(PlayerState, neural_debt)), 4, 1},
    {"heat_tier", "u8", uint32_t(offsetof(PlayerState, heat_tier)), 1, 1},
    {"disguise_tier", "u8", uint32_t(offsetof(PlayerState, disguise_tier)), 1, 1},
    {"crouched", "u8", uint32_t(offsetof(PlayerState, crouched)), 1, 1},
    {"sprinting", "u8", uint32_t(offsetof(PlayerState, sprinting)), 1, 1},
    {"left_weapon", "u8", uint32_t(offsetof(PlayerState, left_weapon)), 1, 1},
    {"right_weapon", "u8", uint32_t(offsetof(PlayerState, right_weapon)), 1, 1},
    {"fire_cd_left", "i32", uint32_t(offsetof(PlayerState, fire_cd_left)), 4, 1},
    {"fire_cd_right", "i32", uint32_t(offsetof(PlayerState, fire_cd_right)), 4, 1},
    {"mounted_vehicle", "u32", uint32_t(offsetof(PlayerState, mounted_vehicle)), 4, 1},
    {"trauma_events", "u32", uint32_t(offsetof(PlayerState, trauma_events)), 4, 1},
};
inline constexpr FieldMeta kCorpseFields[] = {
    {"vel", "vec3", uint32_t(offsetof(Corpse, vel)), 4, 4},
    {"ticks", "i32", uint32_t(offsetof(Corpse, ticks)), 4, 1},
    {"severed_lo", "u32", uint32_t(offsetof(Corpse, severed_lo)), 4, 1},
    {"severed_hi", "u32", uint32_t(offsetof(Corpse, severed_hi)), 4, 1},
    {"impacts", "u16", uint32_t(offsetof(Corpse, impacts)), 2, 1},
    {"cause", "u8", uint32_t(offsetof(Corpse, cause)), 1, 1},
    {"lowered", "u8", uint32_t(offsetof(Corpse, lowered)), 1, 1},
};
inline constexpr FieldMeta kIntelItemFields[] = {
    {"file_id", "u16", uint32_t(offsetof(IntelItem, file_id)), 2, 1},
    {"unlock_type", "u8", uint32_t(offsetof(IntelItem, unlock_type)), 1, 1},
    {"unlock_id", "u8", uint32_t(offsetof(IntelItem, unlock_id)), 1, 1},
    {"collected", "u8", uint32_t(offsetof(IntelItem, collected)), 1, 1},
};
inline constexpr FieldMeta kBossFields[] = {
    {"kind", "u8", uint32_t(offsetof(Boss, kind)), 1, 1},
    {"camo", "u8", uint32_t(offsetof(Boss, camo)), 1, 1},
    {"alerted", "u8", uint32_t(offsetof(Boss, alerted)), 1, 1},
    {"stripped", "u8", uint32_t(offsetof(Boss, stripped)), 1, 1},
    {"reveal_ticks", "i32", uint32_t(offsetof(Boss, reveal_ticks)), 4, 1},
    {"strike_cd", "i32", uint32_t(offsetof(Boss, strike_cd)), 4, 1},
};

inline constexpr ComponentMeta kComponentMeta[] = {
    {"Transform", uint32_t(sizeof(Transform)), uint32_t(alignof(Transform)), uint32_t(std::size(kTransformFields)), kTransformFields},
    {"Velocity", uint32_t(sizeof(Velocity)), uint32_t(alignof(Velocity)), uint32_t(std::size(kVelocityFields)), kVelocityFields},
    {"Health", uint32_t(sizeof(Health)), uint32_t(alignof(Health)), uint32_t(std::size(kHealthFields)), kHealthFields},
    {"Perception", uint32_t(sizeof(Perception)), uint32_t(alignof(Perception)), uint32_t(std::size(kPerceptionFields)), kPerceptionFields},
    {"AgentState", uint32_t(sizeof(AgentState)), uint32_t(alignof(AgentState)), uint32_t(std::size(kAgentStateFields)), kAgentStateFields},
    {"PlayerState", uint32_t(sizeof(PlayerState)), uint32_t(alignof(PlayerState)), uint32_t(std::size(kPlayerStateFields)), kPlayerStateFields},
    {"Corpse", uint32_t(sizeof(Corpse)), uint32_t(alignof(Corpse)), uint32_t(std::size(kCorpseFields)), kCorpseFields},
    {"IntelItem", uint32_t(sizeof(IntelItem)), uint32_t(alignof(IntelItem)), uint32_t(std::size(kIntelItemFields)), kIntelItemFields},
    {"Boss", uint32_t(sizeof(Boss)), uint32_t(alignof(Boss)), uint32_t(std::size(kBossFields)), kBossFields},
};
inline constexpr uint32_t kComponentCount = uint32_t(std::size(kComponentMeta));

// X-macro component registry: add a component to the IDL and the ECS,
// serialization, state hashing and inspector all pick it up automatically.
#define GRIDFALL_COMPONENT_LIST(X) \
    X(Transform) \
    X(Velocity) \
    X(Health) \
    X(Perception) \
    X(AgentState) \
    X(PlayerState) \
    X(Corpse) \
    X(IntelItem) \
    X(Boss)

inline constexpr const char* kComponentNames[] = {
    "Transform",
    "Velocity",
    "Health",
    "Perception",
    "AgentState",
    "PlayerState",
    "Corpse",
    "IntelItem",
    "Boss",
};

} // namespace gridfall::ecs
