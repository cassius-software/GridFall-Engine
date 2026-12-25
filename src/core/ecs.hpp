// ===========================================================================
//  core/ecs.hpp - generational-handle, sparse-set SoA component storage.
//
//  Data-oriented by construction:
//    * one contiguous column per component (perfect cache/SIMD iteration),
//    * O(1) lookup by entity index through a sparse index array,
//    * generational handles so a stale/destroyed reference is detectable
//      instead of silently reading a recycled slot (old-demo failure mode),
//    * component set is generated from content/schema/components.ecs by gridc,
//      so adding a component never requires hand-editing this file.
//
//  No virtual functions, no vtables, no RTTI, no exceptions.
// ===========================================================================
#pragma once

#include <array>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <cstdio>

#include "hash.hpp"
#include "../generated/components_generated.hpp"

namespace gridfall::ecs {

inline constexpr uint32_t kMaxEntities  = 4096;
inline constexpr uint32_t kPoolCapacity = kMaxEntities;

struct Entity {
    uint32_t index      = 0xFFFFFFFFu;
    uint32_t generation = 0xFFFFFFFFu;

    [[nodiscard]] constexpr bool valid() const noexcept { return index != 0xFFFFFFFFu; }
    [[nodiscard]] constexpr bool operator==(const Entity& o) const noexcept {
        return index == o.index && generation == o.generation;
    }
    [[nodiscard]] constexpr bool operator!=(const Entity& o) const noexcept { return !(*this == o); }
};

inline constexpr Entity kNullEntity{};

// ---------------------------------------------------------------------------
// Pool<T>: dense column + sparse index. 64-byte aligned to keep SIMD rows clean.
// ---------------------------------------------------------------------------
template <class T, uint32_t CAP = kPoolCapacity>
struct Pool {
    static_assert(std::is_trivially_copyable_v<T>, "component must be trivially copyable");

    alignas(64) std::array<T, CAP>        data{};
    alignas(64) std::array<uint32_t, CAP> dense_entity{};
    alignas(64) std::array<uint32_t, CAP> dense_generation{};
    alignas(64) std::array<int32_t, kMaxEntities> sparse{};
    uint32_t count = 0;

    Pool() noexcept { sparse.fill(-1); }

    [[nodiscard]] bool has(Entity e) const noexcept {
        if (e.index >= kMaxEntities) return false;
        const int32_t d = sparse[e.index];
        return d >= 0 && dense_generation[static_cast<uint32_t>(d)] == e.generation;
    }

    // Precondition: e is a live handle from World::create().
    T& add(Entity e, const T& value) noexcept {
        if (e.index >= kMaxEntities) return data[0]; // caller bug; never dereference a bogus slot
        const int32_t existing = sparse[e.index];
        if (existing >= 0) {
            data[static_cast<uint32_t>(existing)] = T{};   // clears padding deterministically
            data[static_cast<uint32_t>(existing)] = value;
            return data[static_cast<uint32_t>(existing)];
        }
        const uint32_t d = count++;
        dense_entity[d] = e.index;
        dense_generation[d] = e.generation;
        data[d] = T{};
        data[d] = value;
        sparse[e.index] = static_cast<int32_t>(d);
        return data[d];
    }

    void remove(Entity e) noexcept {
        if (!has(e)) return;
        const uint32_t d = static_cast<uint32_t>(sparse[e.index]);
        const uint32_t last = count - 1;
        if (d != last) {
            data[d] = data[last];
            dense_entity[d] = dense_entity[last];
            dense_generation[d] = dense_generation[last];
            sparse[dense_entity[d]] = static_cast<int32_t>(d);
        }
        --count;
        sparse[e.index] = -1;
    }

    [[nodiscard]] T* get(Entity e) noexcept {
        if (!has(e)) return nullptr;
        return &data[static_cast<uint32_t>(sparse[e.index])];
    }
    [[nodiscard]] const T* get(Entity e) const noexcept {
        if (!has(e)) return nullptr;
        return &data[static_cast<uint32_t>(sparse[e.index])];
    }
    [[nodiscard]] T* get_all() noexcept { return data.data(); }
    [[nodiscard]] const T* get_all() const noexcept { return data.data(); }

    [[nodiscard]] Entity entity_at(uint32_t dense) const noexcept {
        return Entity{dense_entity[dense], dense_generation[dense]};
    }

    void clear() noexcept {
        count = 0;
        sparse.fill(-1);
    }
};

// Forward declaration: Pool<T> accessor trait, specialised once per component
// at the bottom of this file (generated list, never hand-maintained).
template <class T>
struct PoolLookup;

// ---------------------------------------------------------------------------
// World: entity registry + one pool per component (all pools are members, so
// there is no allocation in the hot path and no indirection).
// ---------------------------------------------------------------------------
class World {
public:
    World() noexcept { free_.fill(0); }

#define GF_DECL_POOL(Type) Pool<Type> pool_##Type{};
    GRIDFALL_COMPONENT_LIST(GF_DECL_POOL)
#undef GF_DECL_POOL

    // --- entity lifetime ---------------------------------------------------
    [[nodiscard]] Entity create() noexcept {
        uint32_t idx;
        if (free_count_ > 0) {
            idx = free_[--free_count_];
        } else {
            if (next_index_ >= kMaxEntities) return kNullEntity;
            idx = next_index_++;
        }
        alive_[idx] = 1;
        return Entity{idx, generations_[idx]};
    }

    // Destroys the entity and removes every component attached to it.
    void destroy(Entity e) noexcept {
        if (!alive(e)) return;
#define GF_REMOVE(Type) pool_##Type.remove(e);
        GRIDFALL_COMPONENT_LIST(GF_REMOVE)
#undef GF_REMOVE
        alive_[e.index] = 0;
        ++generations_[e.index];              // stale handles now fail validation
        free_[free_count_++] = e.index;
    }

    [[nodiscard]] bool alive(Entity e) const noexcept {
        return e.index < kMaxEntities && alive_[e.index] != 0 && generations_[e.index] == e.generation;
    }

    [[nodiscard]] uint32_t alive_count() const noexcept { return next_index_ - free_count_; }

    // --- component access --------------------------------------------------
    template <class T>
    [[nodiscard]] Pool<T>& pool() noexcept { return PoolLookup<T>::get(*this); }

    template <class T>
    [[nodiscard]] const Pool<T>& pool() const noexcept { return PoolLookup<T>::get(*this); }

    template <class T>
    T& add(Entity e, const T& v) noexcept { return pool<T>().add(e, v); }

    template <class T>
    [[nodiscard]] T* get(Entity e) noexcept { return pool<T>().get(e); }

    template <class T>
    [[nodiscard]] const T* get(Entity e) const noexcept { return pool<T>().get(e); }

    template <class T>
    [[nodiscard]] bool has(Entity e) const noexcept { return pool<T>().has(e); }

    void clear() noexcept {
        next_index_ = 0;
        free_count_ = 0;
        alive_.fill(0);
        generations_.fill(0);
#define GF_CLEAR(Type) pool_##Type.clear();
        GRIDFALL_COMPONENT_LIST(GF_CLEAR)
#undef GF_CLEAR
    }

    // --- determinism: hash every live component column + the registry ------
    [[nodiscard]] uint64_t state_hash() const noexcept {
        core::Hasher h;
        h.u32(next_index_);
        h.u32(free_count_);
        h.bytes(alive_.data(), alive_.size());
        h.bytes(generations_.data(), generations_.size());
#define GF_HASH(Type) hash_pool(h, pool_##Type);
        GRIDFALL_COMPONENT_LIST(GF_HASH)
#undef GF_HASH
        return h.value();
    }

    // --- inspector (GridEd entity outliner, headless build) ----------------
    void inspect(FILE* out) const noexcept {
        std::fprintf(out, "World: %u alive / %u slots allocated\n", alive_count(), next_index_);
        for (uint32_t i = 0; i < kComponentCount; ++i) {
            const ComponentMeta& m = kComponentMeta[i];
            std::fprintf(out, "  component %-12s size=%2uB align=%2u fields=%u\n",
                         m.name, m.size, m.align, m.field_count);
        }
    }

private:
    template <class H, class T>
    static void hash_pool(H& h, const Pool<T>& p) noexcept {
        h.u32(p.count);
        for (uint32_t i = 0; i < p.count; ++i) {
            h.u32(p.dense_entity[i]);
            h.u32(p.dense_generation[i]);
            h.bytes(&p.data[i], sizeof(T));
        }
    }

    std::array<uint8_t, kMaxEntities>  alive_{};
    std::array<uint32_t, kMaxEntities> generations_{};
    std::array<uint32_t, kMaxEntities> free_{};
    uint32_t next_index_ = 0;
    uint32_t free_count_ = 0;
};

// PoolLookup<T> specialisations, one per component in the IDL.
#define GF_DEF_LOOKUP(Type)                                                       \
    template <>                                                                   \
    struct PoolLookup<Type> {                                                     \
        static inline Pool<Type>& get(World& w) noexcept { return w.pool_##Type; } \
        static inline const Pool<Type>& get(const World& w) noexcept { return w.pool_##Type; } \
    };
GRIDFALL_COMPONENT_LIST(GF_DEF_LOOKUP)
#undef GF_DEF_LOOKUP

} // namespace gridfall::ecs
