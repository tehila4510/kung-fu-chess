#include "doctest.h"
#include "engine/GameEngine.h"
#include "protocol/StateSerializer.h"
#include "server/TrafficStats.h"

#include <string>
#include <thread>
#include <vector>

TEST_CASE("TrafficStats starts at zero") {
    const TrafficStats stats;
    const TrafficSnapshot snap = stats.snapshot();

    CHECK(snap.clientOut.messages == 0);
    CHECK(snap.clientOut.bytes == 0);
    CHECK(snap.clientOutTick.messages == 0);
    CHECK(snap.clientOutTick.bytes == 0);
    CHECK(snap.clientIn.messages == 0);
    CHECK(snap.clientIn.bytes == 0);
    CHECK(snap.redisOut.messages == 0);
    CHECK(snap.redisOut.bytes == 0);
}

TEST_CASE("TrafficStats keeps each direction separate") {
    TrafficStats stats;
    stats.recordClientOut("abc");
    stats.recordClientOut("de");
    stats.recordClientIn("WMe2e4");
    stats.recordRedisOut("payload!");

    const TrafficSnapshot snap = stats.snapshot();
    CHECK(snap.clientOut.messages == 2);
    CHECK(snap.clientOut.bytes == 5);
    CHECK(snap.clientIn.messages == 1);
    CHECK(snap.clientIn.bytes == 6);
    CHECK(snap.redisOut.messages == 1);
    CHECK(snap.redisOut.bytes == 8);
}

TEST_CASE("TrafficStats counts an empty payload as a message of zero bytes") {
    TrafficStats stats;
    stats.recordClientOut("");

    const TrafficSnapshot snap = stats.snapshot();
    CHECK(snap.clientOut.messages == 1);
    CHECK(snap.clientOut.bytes == 0);
    CHECK(snap.clientOutTick.messages == 0);
}

TEST_CASE("TrafficStats counts tick messages as a subset of client output") {
    TrafficStats stats;
    const std::string tick = R"({"reason":"tick","type":"state"})";
    const std::string other = R"({"reason":"ok","type":"state"})";
    stats.recordClientOut(tick);
    stats.recordClientOut(other);

    const TrafficSnapshot snap = stats.snapshot();
    CHECK(snap.clientOut.messages == 2);
    CHECK(snap.clientOut.bytes == tick.size() + other.size());
    CHECK(snap.clientOutTick.messages == 1);
    CHECK(snap.clientOutTick.bytes == tick.size());
}

TEST_CASE("TrafficStats tick count ignores inbound and Redis traffic") {
    TrafficStats stats;
    const std::string tick = R"({"reason":"tick","type":"state"})";
    stats.recordClientIn(tick);
    stats.recordRedisOut(tick);

    CHECK(stats.snapshot().clientOutTick.messages == 0);
}

TEST_CASE("TrafficStats tick detection matches the real state serializer") {
    const GameEngine engine;

    CHECK(TrafficStats::isTickMessage(
        protocol::serializeGameStateJson(engine, {}, "ok", "tick")));
    CHECK_FALSE(TrafficStats::isTickMessage(
        protocol::serializeGameStateJson(engine, {}, "ok", "ok")));
}

TEST_CASE("TrafficStats tick detection is not fooled by other text") {
    CHECK_FALSE(TrafficStats::isTickMessage(""));
    CHECK_FALSE(TrafficStats::isTickMessage("tick"));
    CHECK_FALSE(TrafficStats::isTickMessage(
        protocol::serializeErrorJson("ticket_mismatch")));
    CHECK_FALSE(TrafficStats::isTickMessage(
        protocol::serializeAuthOkJson(R"("reason":"tick")", 1200, "player")));
}

TEST_CASE("TrafficStats does not lose counts across threads") {
    TrafficStats stats;
    constexpr int kThreads = 4;
    constexpr int kPerThread = 5000;

    std::vector<std::thread> threads;
    for (int i = 0; i < kThreads; ++i) {
        threads.emplace_back([&stats] {
            for (int n = 0; n < kPerThread; ++n) {
                stats.recordClientOut("ab");
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }

    const TrafficSnapshot snap = stats.snapshot();
    CHECK(snap.clientOut.messages == kThreads * kPerThread);
    CHECK(snap.clientOut.bytes == 2 * kThreads * kPerThread);
}
