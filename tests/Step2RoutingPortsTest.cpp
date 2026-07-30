#include "doctest.h"

#include "server/redis/GameAllocator.h"
#include "server/redis/InMemoryMatchmakingQueue.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"
#include "util/BlockingWorkQueue.h"

#include <atomic>
#include <chrono>
#include <thread>

using Clock = std::chrono::steady_clock;
using Ms = std::chrono::milliseconds;

namespace {

Clock::time_point at(int ms) {
    return Clock::time_point(Ms(ms));
}

}  // namespace

TEST_CASE("InMemoryRoutingStore user edge and room auth maps") {
    InMemoryRoutingStore store;

    SUBCASE("user edge set get clear") {
        CHECK_FALSE(store.getUserEdge(7).has_value());
        store.setUserEdge(7, "edge-a");
        REQUIRE(store.getUserEdge(7).has_value());
        CHECK(*store.getUserEdge(7) == "edge-a");
        store.clearUserEdge(7);
        CHECK_FALSE(store.getUserEdge(7).has_value());
    }

    SUBCASE("room authoritative set get clear") {
        store.setRoomAuthoritative("42", "auth-b");
        REQUIRE(store.getRoomAuthoritative("42").has_value());
        CHECK(*store.getRoomAuthoritative("42") == "auth-b");
        store.clearRoomAuthoritative("42");
        CHECK_FALSE(store.getRoomAuthoritative("42").has_value());
    }

    SUBCASE("container registry sorted list") {
        store.registerContainer("c2");
        store.registerContainer("c1");
        store.registerContainer("c2");
        const auto listed = store.listAuthoritativeContainers();
        REQUIRE(listed.size() == 2);
        CHECK(listed[0] == "c1");
        CHECK(listed[1] == "c2");
        store.unregisterContainer("c1");
        CHECK(store.listAuthoritativeContainers().size() == 1);
    }
}

TEST_CASE("GameAllocator round-robin over registered containers") {
    InMemoryRoutingStore store;
    GameAllocator allocator(store);

    SUBCASE("empty registry returns nullopt") {
        CHECK_FALSE(allocator.allocate().has_value());
    }

    SUBCASE("cycles through sorted container ids") {
        store.registerContainer("b");
        store.registerContainer("a");
        CHECK(*allocator.allocate() == "a");
        CHECK(*allocator.allocate() == "b");
        CHECK(*allocator.allocate() == "a");
    }
}

TEST_CASE("InMemoryMatchmakingQueue mirrors ELO window and FIFO") {
    InMemoryMatchmakingQueue queue;

    SUBCASE("single waiter cannot self-match") {
        REQUIRE(queue.enqueue(1001, 1500, at(0)));
        CHECK_FALSE(queue.tryMatch(1001).has_value());
        CHECK(queue.contains(1001));
    }

    SUBCASE("exactly 100 apart matches earliest as white") {
        REQUIRE(queue.enqueue(10, 1500, at(0)));
        REQUIRE(queue.enqueue(20, 1600, at(10)));
        const auto matched = queue.tryMatch(20);
        REQUIRE(matched.has_value());
        CHECK(matched->white == 10);
        CHECK(matched->black == 20);
        CHECK(queue.size() == 0);
    }

    SUBCASE("101 apart does not match") {
        REQUIRE(queue.enqueue(10, 1500, at(0)));
        REQUIRE(queue.enqueue(20, 1601, at(10)));
        CHECK_FALSE(queue.tryMatch(20).has_value());
        CHECK(queue.size() == 2);
    }

    SUBCASE("earliest queuedAt among candidates wins") {
        REQUIRE(queue.enqueue(10, 1520, at(30)));
        REQUIRE(queue.enqueue(11, 1480, at(5)));
        REQUIRE(queue.enqueue(12, 1550, at(20)));
        REQUIRE(queue.enqueue(99, 1500, at(100)));
        const auto matched = queue.tryMatch(99);
        REQUIRE(matched.has_value());
        CHECK(matched->white == 11);
        CHECK(matched->black == 99);
    }

    SUBCASE("expire removes timed-out waiters") {
        REQUIRE(queue.enqueue(1, 1500, at(0)));
        REQUIRE(queue.enqueue(2, 1500, at(100)));
        const auto expired = queue.expire(at(0) + Ms(InMemoryMatchmakingQueue::queueTimeoutMs()));
        REQUIRE(expired.size() == 1);
        CHECK(expired[0] == 1);
        CHECK_FALSE(queue.contains(1));
        CHECK(queue.contains(2));
    }

    // Mirrors MatchQueueTest "MatchQueue enqueue rejects duplicate id".
    SUBCASE("enqueue rejects duplicate id") {
        REQUIRE(queue.enqueue(1, 1500, at(0)));
        CHECK_FALSE(queue.enqueue(1, 1600, at(10)));
        CHECK(queue.size() == 1);
        CHECK(queue.bucketSize(1500) == 1);
        CHECK(queue.bucketSize(1600) == 0);
    }
}

TEST_CASE("InMemorySessionTicketStore consume-once with TTL") {
    InMemorySessionTicketStore store;

    SUBCASE("first mark succeeds second fails") {
        CHECK(store.tryMarkUsed("n1", 60));
        CHECK_FALSE(store.tryMarkUsed("n1", 60));
    }

    SUBCASE("empty nonce or non-positive ttl rejected") {
        CHECK_FALSE(store.tryMarkUsed("", 60));
        CHECK_FALSE(store.tryMarkUsed("n2", 0));
    }

    SUBCASE("expired entry can be marked again") {
        REQUIRE(store.tryMarkUsed("n3", 1));
        std::this_thread::sleep_for(Ms(1100));
        CHECK(store.tryMarkUsed("n3", 60));
    }
}

TEST_CASE("BlockingWorkQueue runs submitted work on workers") {
    BlockingWorkQueue queue(2);
    std::atomic<int> hits{0};

    for (int i = 0; i < 8; ++i) {
        queue.submit([&hits] { hits.fetch_add(1); });
    }

    queue.shutdown();
    CHECK(hits.load() == 8);
}
