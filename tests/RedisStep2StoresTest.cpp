#include "doctest.h"

#include "server/redis/RedisClient.h"
#include "server/redis/RedisMatchmakingQueue.h"
#include "server/redis/RedisSessionTicketStore.h"
#include "server/redis/SessionTicketService.h"

#include <chrono>
#include <cstdlib>
#include <string>

namespace {

const char* redisTestUrl() {
    const char* url = std::getenv("KFC_REDIS_TEST_URL");
    if (url != nullptr && url[0] != '\0') {
        return url;
    }
    return nullptr;
}

int statusInt(SessionTicketStatus s) {
    return static_cast<int>(s);
}

}  // namespace

TEST_CASE("RedisSessionTicketStore consume-once NX EX (gated)") {
    const char* url = redisTestUrl();
    if (url == nullptr) {
        MESSAGE("skipped: set KFC_REDIS_TEST_URL to run Redis integration test");
        return;
    }

    RedisClient redis(url);
    RedisSessionTicketStore store(redis);
    SessionTicketService tickets("redis-it-secret", store);

    const std::string ticket = tickets.issue(99, "7");
    CHECK(statusInt(tickets.validate(ticket, 99, "7")) ==
          statusInt(SessionTicketStatus::Ok));
    CHECK(statusInt(tickets.validate(ticket, 99, "7")) ==
          statusInt(SessionTicketStatus::Replay));
}

TEST_CASE("RedisMatchmakingQueue ELO pair and expire (gated)") {
    const char* url = redisTestUrl();
    if (url == nullptr) {
        MESSAGE("skipped: set KFC_REDIS_TEST_URL to run Redis integration test");
        return;
    }

    RedisClient redis(url);
    RedisMatchmakingQueue queue(redis);

    // Isolate from leftover keys.
    queue.remove(1001);
    queue.remove(1002);

    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    REQUIRE(queue.enqueue(1001, 1500, t0));
    REQUIRE(queue.enqueue(1002, 1520, t0 + std::chrono::milliseconds(1)));
    REQUIRE(queue.contains(1001));
    REQUIRE(queue.contains(1002));

    const auto matched = queue.tryMatch(1002);
    REQUIRE(matched.has_value());
    CHECK(matched->white == 1001);
    CHECK(matched->black == 1002);
    CHECK_FALSE(queue.contains(1001));
    CHECK_FALSE(queue.contains(1002));

    REQUIRE(queue.enqueue(1001, 1500, t0));
    const auto expired = queue.expire(
        t0 + std::chrono::milliseconds(RedisMatchmakingQueue::queueTimeoutMs() + 1));
    REQUIRE(expired.size() == 1);
    CHECK(expired[0] == 1001);
    CHECK_FALSE(queue.contains(1001));
}
