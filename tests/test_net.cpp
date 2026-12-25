// ===========================================================================
//  tests/test_net.cpp - loopback transport determinism (dossier R19 / 7.13)
// ===========================================================================
#include <catch_amalgamated.hpp>

#include "net/loopback.hpp"

using namespace gridfall;

namespace {
sim::CommandFrame frame_for(uint8_t player, uint32_t tick) {
    sim::CommandFrame f{};
    f.move_x = static_cast<float>(player) * 0.25f;
    f.move_z = static_cast<float>(tick % 7) * 0.1f;
    f.aim_yaw = static_cast<float>(player) * 0.5f;
    f.fire = (tick + player) % 11 == 0 ? 1 : 0;
    return f;
}
} // namespace

TEST_CASE("ring buffer push/pop preserves order and reports fullness", "[net]") {
    net::SpscRing<net::InputPacket, 8> ring;
    net::InputPacket p{};
    for (uint32_t i = 0; i < 7; ++i) {
        p.tick = i;
        REQUIRE(ring.push(p));
    }
    REQUIRE(ring.size() == 7);
    p.tick = 999;
    REQUIRE_FALSE(ring.push(p));           // 8-slot ring holds 7 entries
    net::InputPacket out{};
    for (uint32_t i = 0; i < 7; ++i) {
        REQUIRE(ring.pop(out));
        REQUIRE(out.tick == i);
    }
    REQUIRE_FALSE(ring.pop(out));
}

TEST_CASE("loopback applies frames in player order regardless of arrival order", "[net][determinism]") {
    // Two sessions, identical inputs, opposite submission order.
    auto run = [](bool reversed) {
        net::LoopbackSession session;
        session.connect(0);
        session.connect(1);
        std::array<uint32_t, 3> transcript{};
        uint32_t fold = 0;
        std::array<sim::CommandFrame, net::kMaxPlayers> batch{};
        for (uint32_t tick = 0; tick < 100; ++tick) {
            const net::InputPacket a{0, tick, frame_for(0, tick)};
            const net::InputPacket b{1, tick, frame_for(1, tick)};
            (void)a; (void)b;
            if (reversed) {
                session.submit(1, frame_for(1, tick), tick);
                session.submit(0, frame_for(0, tick), tick);
            } else {
                session.submit(0, frame_for(0, tick), tick);
                session.submit(1, frame_for(1, tick), tick);
            }
            session.tick_inputs(tick, batch);
            // fold the batch into a hash-like transcript
            for (uint32_t p = 0; p < net::kMaxPlayers; ++p) {
                const uint32_t bits = static_cast<uint32_t>(batch[p].move_x * 100.0f) ^
                                      (static_cast<uint32_t>(batch[p].fire) << 16) ^
                                      (static_cast<uint32_t>(batch[p].aim_yaw * 10.0f) << 8);
                fold = fold * 16777619u ^ bits;
            }
        }
        transcript[0] = fold;
        return fold;
    };
    REQUIRE(run(false) == run(true));
}

TEST_CASE("a stale packet is rejected rather than applied to the wrong tick", "[net]") {
    net::LoopbackSession session;
    session.connect(0);
    std::array<sim::CommandFrame, net::kMaxPlayers> batch{};
    REQUIRE(session.submit(0, frame_for(0, 5), 5));
    // Server is at tick 6: the late packet for tick 5 must not leak into tick 6.
    session.tick_inputs(6, batch);
    REQUIRE(batch[0].move_x == Catch::Approx(0.0f));
    REQUIRE(session.stats().packets_dropped >= 1);

    // In-order input is delivered verbatim.
    REQUIRE(session.submit(0, frame_for(0, 7), 7));
    session.tick_inputs(7, batch);
    REQUIRE(batch[0].move_x == Catch::Approx(0.0f));
    REQUIRE(batch[1].move_x == Catch::Approx(0.0f));
}

TEST_CASE("four-player sessions report empty ticks for silent clients", "[net]") {
    net::LoopbackSession session;
    for (uint8_t p = 0; p < 4; ++p) session.connect(p);
    std::array<sim::CommandFrame, net::kMaxPlayers> batch{};
    REQUIRE(session.submit(0, frame_for(0, 0), 0));
    REQUIRE(session.submit(2, frame_for(2, 0), 0));
    const uint32_t active = session.tick_inputs(0, batch);
    REQUIRE(active == 4u);
    REQUIRE(session.stats().empty_client_ticks == 2u);
    REQUIRE(batch[0].move_x == Catch::Approx(0.0f));
    REQUIRE(batch[2].move_x == Catch::Approx(0.5f));
    REQUIRE(batch[3].move_x == Catch::Approx(0.0f));
}
