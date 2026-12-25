// ===========================================================================
//  net/loopback.hpp - in-process loopback transport (1-4 players)
//
//  Dossier risk R19: co-op netcode bolted on late breaks determinism. The fix is
//  to route input through the network path from day one, even in single-player.
//  This is the M0/M1 slice of that path:
//
//    client --CommandFrame--> SPSC ring --> session (server-authoritative tick)
//                                            |
//                                            +--> ordered frames for tick N
//
//  Rules enforced here and tested in tests/test_net.cpp:
//    * frames are applied in ascending player-index order within a tick, so the
//      order in which packets arrive can never change the simulation,
//    * a slow client is dropped with a counted statistic instead of stalling,
//    * nothing in this header reads a wall clock; ticks are simulation ticks.
//
//  Snapshot deltas, rollback reconciliation and hit lag compensation are M4
//  work and are NOT implemented (see STATUS.md).
// ===========================================================================
#pragma once

#include <array>
#include <cstdint>
#include <atomic>

#include "../sim/command_frame.hpp"

namespace gridfall::net {

inline constexpr uint32_t kMaxPlayers  = 4;
inline constexpr uint32_t kRingSize    = 256;   // power of two
inline constexpr uint32_t kPlayerNone  = 0xFFu;

struct InputPacket {
    uint8_t             player = kPlayerNone;
    uint32_t            tick = 0;
    sim::CommandFrame   frame{};
};

// Single-producer / single-consumer lock-free ring.
template <class T, uint32_t N>
class SpscRing {
    static_assert((N & (N - 1)) == 0, "ring size must be a power of two");

public:
    bool push(const T& v) noexcept {
        const uint32_t head = head_.load(std::memory_order_relaxed);
        const uint32_t next = (head + 1) & (N - 1);
        if (next == tail_.load(std::memory_order_acquire)) return false;   // full
        buf_[head] = v;
        head_.store(next, std::memory_order_release);
        return true;
    }

    bool pop(T& out) noexcept {
        const uint32_t tail = tail_.load(std::memory_order_relaxed);
        if (tail == head_.load(std::memory_order_acquire)) return false;   // empty
        out = buf_[tail];
        tail_.store((tail + 1) & (N - 1), std::memory_order_release);
        return true;
    }

    [[nodiscard]] uint32_t size() const noexcept {
        const uint32_t head = head_.load(std::memory_order_acquire);
        const uint32_t tail = tail_.load(std::memory_order_acquire);
        return (head - tail) & (N - 1);
    }

private:
    std::array<T, N> buf_{};
    std::atomic<uint32_t> head_{0};
    std::atomic<uint32_t> tail_{0};
};

struct LoopbackStats {
    uint32_t packets_sent = 0;
    uint32_t packets_dropped = 0;     // ring overflow (slow client)
    uint32_t ticks_served = 0;
    uint32_t empty_client_ticks = 0;  // frame synthesised for a silent client
};

// Server-side view of the loopback transport: collects one frame per player per
// tick and hands the simulation a deterministic, ordered batch.
class LoopbackSession {
public:
    LoopbackSession() = default;

    void connect(uint8_t player) noexcept {
        if (player < kMaxPlayers) connected_[player] = 0;   // slot live
        if (player < kMaxPlayers) pending_[player] = {};
        if (player < kMaxPlayers) queued_[player] = 0;
    }

    void disconnect(uint8_t player) noexcept {
        if (player < kMaxPlayers) connected_[player] = 1;
    }

    // Called every tick by each client (or by the local player).
    bool submit(uint8_t player, const sim::CommandFrame& frame, uint32_t tick) noexcept {
        if (player >= kMaxPlayers || connected_[player]) return false;
        InputPacket p{};
        p.player = player;
        p.tick = tick;
        p.frame = frame;
        ++stats_.packets_sent;
        // Latest frame per (player, tick) wins: input is level-triggered, so a
        // newer packet supersedes an older unsent one for the same tick.
        if (queued_[player] && pending_[player].tick == tick) {
            pending_[player] = p;
            return true;
        }
        if (!ring_.push(p)) {
            ++stats_.packets_dropped;
            return false;
        }
        return true;
    }

    // Server: drains the transport and returns the per-player frames for `tick`,
    // ordered by ascending player index. Missing clients get an empty frame so
    // the tick always has kMaxPlayers entries (deterministic shape).
    uint32_t tick_inputs(uint32_t tick, std::array<sim::CommandFrame, kMaxPlayers>& out) noexcept {
        for (auto& f : out) f = sim::CommandFrame{};
        std::array<uint8_t, kMaxPlayers> have{};
        InputPacket pkt{};
        while (ring_.pop(pkt)) {
            if (pkt.tick != tick) { ++stats_.packets_dropped; continue; }
            if (pkt.player < kMaxPlayers) {
                out[pkt.player] = pkt.frame;      // ordered by index, not arrival
                have[pkt.player] = 1;
            }
        }
        uint32_t active = 0;
        for (uint32_t i = 0; i < kMaxPlayers; ++i) {
            if (connected_[i]) continue;
            ++active;
            if (!have[i]) ++stats_.empty_client_ticks;
        }
        ++stats_.ticks_served;
        queued_.fill(0);
        return active;
    }

    [[nodiscard]] const LoopbackStats& stats() const noexcept { return stats_; }

private:
    SpscRing<InputPacket, kRingSize> ring_{};
    std::array<InputPacket, kMaxPlayers> pending_{};
    std::array<uint8_t, kMaxPlayers> connected_{1, 1, 1, 1};   // 1 = slot free
    std::array<uint8_t, kMaxPlayers> queued_{};
    LoopbackStats stats_{};
};

} // namespace gridfall::net
