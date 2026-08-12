#include "doctest.h"
#include "server/ConnectionRegistry.h"
#include "server/MatchCoordinator.h"
#include "server/redis/InMemoryMatchmakingQueue.h"

#include <chrono>
#include <cstdint>
#include <memory>

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;

namespace {

ConnectionHdl makeHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}

bool sameHdl(ConnectionHdl a, ConnectionHdl b) {
    return !a.owner_before(b) && !b.owner_before(a);
}

ConnectionHdl registerAuth(ConnectionRegistry& registry,
                           std::shared_ptr<void>& alive,
                           const std::string& username, int rating,
                           std::int64_t userId) {
    ConnectionHdl hdl = makeHdl(alive);
    registry.registerConnection(hdl);
    registry.setAuthenticated(hdl, username, rating, userId);
    return hdl;
}

}  // namespace

TEST_CASE("MatchCoordinator play rejects invalid states") {
    ConnectionRegistry registry;
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator(registry, queue);

    SUBCASE("missing connection") {
        std::shared_ptr<void> alive;
        ConnectionHdl ghost = makeHdl(alive);
        const MatchPlayResult result = coordinator.play(ghost);
        CHECK(result.kind == MatchPlayResult::Kind::Rejected);
        CHECK(result.rejectReason == "not_authenticated");
    }

    SUBCASE("PendingAuth") {
        std::shared_ptr<void> alive;
        ConnectionHdl hdl = makeHdl(alive);
        registry.registerConnection(hdl);
        const MatchPlayResult result = coordinator.play(hdl);
        CHECK(result.kind == MatchPlayResult::Kind::Rejected);
        CHECK(result.rejectReason == "not_authenticated");
    }

    SUBCASE("Viewer") {
        std::shared_ptr<void> alive;
        ConnectionHdl hdl = makeHdl(alive);
        registry.registerConnection(hdl);
        registry.setViewer(hdl, "v", 1500);
        const MatchPlayResult result = coordinator.play(hdl);
        CHECK(result.kind == MatchPlayResult::Kind::Rejected);
        CHECK(result.rejectReason == "viewer_cannot_play");
    }

    SUBCASE("already Queued") {
        std::shared_ptr<void> alive;
        ConnectionHdl hdl = registerAuth(registry, alive, "q", 1500, 1);
        REQUIRE(coordinator.play(hdl).kind == MatchPlayResult::Kind::Searching);
        const MatchPlayResult again = coordinator.play(hdl);
        CHECK(again.kind == MatchPlayResult::Kind::Rejected);
        CHECK(again.rejectReason == "already_searching");
    }

    SUBCASE("missing userId") {
        std::shared_ptr<void> alive;
        ConnectionHdl hdl = registerAuth(registry, alive, "nouser", 1500, 0);
        const MatchPlayResult result = coordinator.play(hdl);
        CHECK(result.kind == MatchPlayResult::Kind::Rejected);
        CHECK(result.rejectReason == "not_authenticated");
    }
}

TEST_CASE("MatchCoordinator play alone yields Searching") {
    ConnectionRegistry registry;
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator(registry, queue);
    std::shared_ptr<void> alive;
    ConnectionHdl hdl = registerAuth(registry, alive, "solo", 1500, 1);

    const MatchPlayResult result = coordinator.play(hdl);
    CHECK(result.kind == MatchPlayResult::Kind::Searching);
    REQUIRE(registry.getClient(hdl) != nullptr);
    CHECK(registry.getClient(hdl)->state == ClientState::Queued);
    CHECK(queue.contains(1));
}

TEST_CASE("MatchCoordinator play matches two compatible waiters by userId") {
    ConnectionRegistry registry;
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator(registry, queue);
    std::shared_ptr<void> aliveW;
    std::shared_ptr<void> aliveB;
    ConnectionHdl first = registerAuth(registry, aliveW, "white_waiter", 1500, 1);
    ConnectionHdl second = registerAuth(registry, aliveB, "black_joiner", 1550, 2);

    REQUIRE(coordinator.play(first).kind == MatchPlayResult::Kind::Searching);
    const MatchPlayResult result = coordinator.play(second);
    REQUIRE(result.kind == MatchPlayResult::Kind::Matched);
    CHECK(sameHdl(result.white, first));
    CHECK(sameHdl(result.black, second));
    CHECK(result.whiteUserId == 1);
    CHECK(result.blackUserId == 2);
    CHECK_FALSE(queue.contains(1));
    CHECK_FALSE(queue.contains(2));

    // MatchCoordinator must not seat anyone.
    CHECK(registry.getClient(first)->state == ClientState::Queued);
    CHECK(registry.getClient(second)->state == ClientState::Queued);
    CHECK(registry.getClient(first)->matchId == -1);
    CHECK(registry.getClient(second)->matchId == -1);
    CHECK(registry.getClient(first)->color == '?');
    CHECK(registry.getClient(second)->color == '?');
}

TEST_CASE("MatchCoordinator playForUser Auth path without registry Queued") {
    ConnectionRegistry registry;
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator(registry, queue);

    SUBCASE("rejects non-positive userId") {
        const MatchPlayResult bad = coordinator.playForUser(0, 1500);
        CHECK(bad.kind == MatchPlayResult::Kind::Rejected);
        CHECK(bad.rejectReason == "not_authenticated");
    }

    SUBCASE("alone yields Searching and does not touch registry") {
        const MatchPlayResult result = coordinator.playForUser(42, 1500);
        CHECK(result.kind == MatchPlayResult::Kind::Searching);
        CHECK(queue.contains(42));
        CHECK(registry.size() == 0);
    }

    SUBCASE("two players match by userId only") {
        REQUIRE(coordinator.playForUser(10, 1500).kind ==
                MatchPlayResult::Kind::Searching);
        const MatchPlayResult matched = coordinator.playForUser(11, 1520);
        REQUIRE(matched.kind == MatchPlayResult::Kind::Matched);
        CHECK(matched.whiteUserId == 10);
        CHECK(matched.blackUserId == 11);
        CHECK_FALSE(queue.contains(10));
        CHECK_FALSE(queue.contains(11));
    }
}

TEST_CASE("MatchCoordinator expire after timeout") {
    ConnectionRegistry registry;
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator(registry, queue);
    std::shared_ptr<void> alive;
    ConnectionHdl hdl = registerAuth(registry, alive, "late", 1500, 1);

    REQUIRE(coordinator.play(hdl).kind == MatchPlayResult::Kind::Searching);
    CHECK(registry.getClient(hdl)->state == ClientState::Queued);

    const auto events = coordinator.expire(
        Clock::now() + Ms(InMemoryMatchmakingQueue::queueTimeoutMs() + 1));
    REQUIRE(events.size() == 1);
    CHECK(sameHdl(events[0].hdl, hdl));
    CHECK(registry.getClient(hdl)->state == ClientState::Authenticated);
    CHECK(registry.getClient(hdl)->matchId == -1);
    CHECK(registry.getClient(hdl)->color == '?');
    CHECK_FALSE(queue.contains(1));
}

TEST_CASE("MatchCoordinator removeFromQueue by userId drops waiter") {
    ConnectionRegistry registry;
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator(registry, queue);
    std::shared_ptr<void> aliveA;
    std::shared_ptr<void> aliveB;
    ConnectionHdl first = registerAuth(registry, aliveA, "gone", 1500, 1);
    ConnectionHdl second = registerAuth(registry, aliveB, "later", 1500, 2);

    REQUIRE(coordinator.play(first).kind == MatchPlayResult::Kind::Searching);
    coordinator.removeFromQueue(1);
    CHECK_FALSE(queue.contains(1));

    // Removed id must not expire or match.
    const auto events = coordinator.expire(
        Clock::now() + Ms(InMemoryMatchmakingQueue::queueTimeoutMs() + 1));
    CHECK(events.empty());
    CHECK(registry.getClient(first)->state == ClientState::Queued);

    const MatchPlayResult result = coordinator.play(second);
    CHECK(result.kind == MatchPlayResult::Kind::Searching);
    CHECK(registry.getClient(second)->state == ClientState::Queued);
}

TEST_CASE("MatchCoordinator skips non-Queued or missing hdl and requeues live") {
    ConnectionRegistry registry;
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator(registry, queue);
    std::shared_ptr<void> aliveW;
    std::shared_ptr<void> aliveB;
    ConnectionHdl first = registerAuth(registry, aliveW, "stale", 1500, 10);
    ConnectionHdl second = registerAuth(registry, aliveB, "live", 1500, 20);

    REQUIRE(coordinator.play(first).kind == MatchPlayResult::Kind::Searching);
    // Simulate soft-disconnect / gone connection: drop registry mapping but leave
    // a stale queue entry, then enqueue joiner against it via raw queue.
    registry.removeConnection(first);
    aliveW.reset();
    REQUIRE(queue.contains(10));

    const MatchPlayResult result = coordinator.play(second);
    CHECK(result.kind == MatchPlayResult::Kind::Searching);
    CHECK_FALSE(queue.contains(10));
    CHECK(queue.contains(20));
    CHECK(registry.getClient(second)->state == ClientState::Queued);
}

TEST_CASE("MatchCoordinator does not match Seated userId left in queue") {
    ConnectionRegistry registry;
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator(registry, queue);
    std::shared_ptr<void> aliveW;
    std::shared_ptr<void> aliveB;
    ConnectionHdl first = registerAuth(registry, aliveW, "seated", 1500, 30);
    ConnectionHdl second = registerAuth(registry, aliveB, "joiner", 1500, 40);

    REQUIRE(coordinator.play(first).kind == MatchPlayResult::Kind::Searching);
    // Rebind/seat path never touches the queue; a stale entry must not match.
    registry.setSeated(first, 1, 'W');
    REQUIRE(queue.contains(30));

    const MatchPlayResult result = coordinator.play(second);
    CHECK(result.kind == MatchPlayResult::Kind::Searching);
    CHECK_FALSE(queue.contains(30));
    CHECK(queue.contains(40));
}
