#pragma once
// ---------------------------------------------------------------------------
//  Lock-free, zero-allocation SPSC binary ring-buffer telemetry profiler
// ---------------------------------------------------------------------------
//  Presentation/diagnostic only: NEVER hashed into Simulation::state_hash(),
//  NEVER reads a wall clock inside simulation code (callers supply tick and
//  subtick explicitly). Fixed 32-byte POD records fit two per 64-byte cacheline.
// ---------------------------------------------------------------------------

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace gridfall::telemetry {

enum class EventKind : uint16_t {
    None             = 0,
    SimTickBegin     = 1,
    SimTickEnd       = 2,
    PhaseDuration    = 3,
    FirearmState     = 4,
    AiConceptTopK    = 5,
    AudioCueEmitted  = 6,
    DestructionEvent = 7,
    FrameDropWarning = 8,
};

struct alignas(32) Record {
    uint64_t tick    = 0;
    uint32_t subtick = 0;
    uint16_t kind    = 0;
    uint16_t tag     = 0;
    uint32_t a       = 0;
    uint32_t b       = 0;
    float    value   = 0.0f;
    uint32_t flags   = 0;
};
static_assert(sizeof(Record) == 32, "telemetry::Record must remain 32 bytes");
static_assert(std::is_trivially_copyable_v<Record>, "telemetry::Record must be trivially copyable");

template <size_t Capacity>
class SpscRing {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "SpscRing Capacity must be a power of two >= 2");

public:
    static constexpr size_t kMask = Capacity - 1;

    // Single producer: non-blocking push. Returns false and increments dropped_ if full.
    bool push(const Record& rec) noexcept {
        const size_t head = head_.load(std::memory_order_relaxed);
        const size_t tail = tail_.load(std::memory_order_acquire);
        if ((head - tail) >= Capacity) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        slots_[head & kMask] = rec;
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    // Single consumer: non-blocking pop. Returns false if empty.
    bool pop(Record& out) noexcept {
        const size_t tail = tail_.load(std::memory_order_relaxed);
        const size_t head = head_.load(std::memory_order_acquire);
        if (tail == head) {
            return false;
        }
        out = slots_[tail & kMask];
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    [[nodiscard]] size_t size_approx() const noexcept {
        const size_t head = head_.load(std::memory_order_acquire);
        const size_t tail = tail_.load(std::memory_order_acquire);
        return head - tail;
    }

    [[nodiscard]] uint64_t dropped() const noexcept {
        return dropped_.load(std::memory_order_relaxed);
    }

    void reset() noexcept {
        head_.store(0, std::memory_order_relaxed);
        tail_.store(0, std::memory_order_relaxed);
        dropped_.store(0, std::memory_order_relaxed);
    }

private:
    alignas(64) std::atomic<size_t> head_{0};
    alignas(64) std::atomic<size_t> tail_{0};
    alignas(64) std::atomic<uint64_t> dropped_{0};
    alignas(64) std::array<Record, Capacity> slots_{};
};

} // namespace gridfall::telemetry
