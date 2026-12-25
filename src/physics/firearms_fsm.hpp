#pragma once
// ---------------------------------------------------------------------------
//  Deterministic Firearms Operating-Mechanics State Machine (Gate 1 foundation)
// ---------------------------------------------------------------------------
//  Clean-room generic platform mechanics (zero commercial trademarks):
//    * Closed-bolt (30+1): chamber state distinct from seated magazine.
//      Tactical reload retains the partial magazine in the pouch and preserves
//      the chambered round (NEVER racks slide/charging handle unnecessarily).
//    * Open-bolt (30+0): no chambered round when bolt is back; fires directly
//      from magazine feed lips on trigger release.
//    * LRBHO (Last-Round Bolt Hold Open): configurable per platform.
//    * Height-over-bore (HOB): linear sightline vs. boreline low-impact offset.
// ---------------------------------------------------------------------------

#include <algorithm>
#include <array>
#include <cstdint>

namespace gridfall::firearms {

enum class BoltType : uint8_t {
    ClosedBolt = 0, // supports +1 chambered round
    OpenBolt   = 1, // +0; no chamber retention
};

enum class ActionState : uint8_t {
    Ready         = 0,
    BoltLockedOpen = 1,
    EmptyClosed   = 2,
};

struct PlatformSpec {
    BoltType bolt_type   = BoltType::ClosedBolt;
    bool     has_lrbho   = true;   // Last-Round Bolt Hold Open
    uint8_t  mag_cap     = 30;     // standard magazine capacity
    float    hob_m       = 0.066f; // sight-axis height above bore-axis (metres)
    float    zero_dist_m = 50.0f;  // sight zero distance (metres)
};

enum class FireResult : uint8_t {
    Fired        = 0,
    DryClick     = 1,
    BoltIsLocked = 2,
};

enum class ReloadResult : uint8_t {
    NoMagAvailable      = 0,
    TacticalNoRack      = 1, // closed-bolt w/ chambered round: swap mag only, preserve +1
    DryWithBoltRelease  = 2, // LRBHO engaged: seat mag + release bolt into chamber
    DryWithRackRequired = 3, // empty closed chamber (no LRBHO or empty +0): seat mag + cycle bolt
    OpenBoltSeated      = 4, // open-bolt: seat mag, bolt remains ready/back
};

struct RetainedMagPool {
    static constexpr uint8_t kMaxMags = 8;
    std::array<uint8_t, kMaxMags> rounds{};
    uint8_t count = 0;

    bool push(uint8_t r) noexcept {
        if (count >= kMaxMags) return false;
        rounds[count++] = r;
        return true;
    }

    // Selects the fullest retained magazine (> 0 rounds). Returns 0 if none available.
    uint8_t pop_fullest() noexcept {
        uint8_t best_idx = kMaxMags;
        uint8_t best_val = 0;
        for (uint8_t i = 0; i < count; ++i) {
            if (rounds[i] > best_val) {
                best_val = rounds[i];
                best_idx = i;
            }
        }
        if (best_idx == kMaxMags) return 0;
        rounds[best_idx] = rounds[--count];
        rounds[count] = 0;
        return best_val;
    }

    [[nodiscard]] uint32_t total_rounds() const noexcept {
        uint32_t sum = 0;
        for (uint8_t i = 0; i < count; ++i) sum += rounds[i];
        return sum;
    }
};

struct WeaponState {
    PlatformSpec    spec{};
    uint8_t         mag_rounds = 0;
    bool            chambered  = false;
    bool            mag_seated = false;
    ActionState     action     = ActionState::EmptyClosed;
    RetainedMagPool pouch{};
    uint32_t        racks_performed = 0;
    uint32_t        bolt_releases   = 0;

    [[nodiscard]] uint32_t total_loaded_rounds() const noexcept {
        return static_cast<uint32_t>(mag_rounds) + (chambered ? 1u : 0u);
    }

    void init_loaded(const PlatformSpec& s, uint8_t spare_full_mags, bool plus_one) noexcept {
        spec = s;
        mag_rounds = s.mag_cap;
        mag_seated = true;
        pouch = RetainedMagPool{};
        racks_performed = 0;
        bolt_releases = 0;
        for (uint8_t i = 0; i < spare_full_mags && i < RetainedMagPool::kMaxMags; ++i) {
            pouch.push(s.mag_cap);
        }
        if (s.bolt_type == BoltType::ClosedBolt) {
            chambered = plus_one;
            action = plus_one ? ActionState::Ready : ActionState::EmptyClosed;
        } else {
            chambered = false;
            action = ActionState::Ready;
        }
    }

    FireResult pull_trigger() noexcept {
        if (spec.bolt_type == BoltType::ClosedBolt) {
            if (action == ActionState::BoltLockedOpen) return FireResult::BoltIsLocked;
            if (!chambered) return FireResult::DryClick;
            // Fire chambered round, then cycle next round from seated mag if present.
            if (mag_seated && mag_rounds > 0) {
                --mag_rounds;
                chambered = true;
                action = ActionState::Ready;
            } else {
                chambered = false;
                action = spec.has_lrbho ? ActionState::BoltLockedOpen : ActionState::EmptyClosed;
            }
            return FireResult::Fired;
        }

        // Open-bolt: fires directly from seated magazine feed lips (+0 chamber).
        chambered = false;
        if (mag_seated && mag_rounds > 0) {
            --mag_rounds;
            action = ActionState::Ready;
            return FireResult::Fired;
        }
        action = ActionState::BoltLockedOpen;
        return FireResult::DryClick;
    }

    ReloadResult reload() noexcept {
        const uint8_t next_mag = pouch.pop_fullest();
        if (next_mag == 0) return ReloadResult::NoMagAvailable;

        // Retain partially spent magazine in pouch instead of discarding rounds.
        if (mag_seated && mag_rounds > 0) {
            pouch.push(mag_rounds);
        }

        mag_rounds = next_mag;
        mag_seated = true;

        if (spec.bolt_type == BoltType::OpenBolt) {
            chambered = false;
            action = ActionState::Ready;
            return ReloadResult::OpenBoltSeated;
        }

        // Closed-bolt with round already in chamber: NEVER rack slide/charging handle!
        if (chambered) {
            action = ActionState::Ready;
            return ReloadResult::TacticalNoRack;
        }

        // Closed-bolt empty chamber:
        if (action == ActionState::BoltLockedOpen && spec.has_lrbho) {
            if (mag_rounds > 0) {
                --mag_rounds;
                chambered = true;
                action = ActionState::Ready;
                ++bolt_releases;
            }
            return ReloadResult::DryWithBoltRelease;
        }

        if (mag_rounds > 0) {
            --mag_rounds;
            chambered = true;
            action = ActionState::Ready;
            ++racks_performed;
        }
        return ReloadResult::DryWithRackRequired;
    }

    // Linear sightline vs. boreline vertical offset (negative = impacts BELOW aim point).
    [[nodiscard]] static constexpr float hob_offset_y(float range_m, float hob_m, float zero_dist_m) noexcept {
        if (zero_dist_m <= 0.0f) return -hob_m;
        return -hob_m * (1.0f - (range_m / zero_dist_m));
    }
};

} // namespace gridfall::firearms
