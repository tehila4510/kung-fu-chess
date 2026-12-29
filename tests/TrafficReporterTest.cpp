#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"
#include "server/TrafficReporter.h"

#include <chrono>
#include <memory>
#include <string>

using std::chrono::milliseconds;

TEST_CASE("TrafficReporter formats every counter") {
    TrafficSnapshot snapshot;
    snapshot.clientOut = {5, 500};
    snapshot.clientOutTick = {3, 300};
    snapshot.clientIn = {2, 20};
    snapshot.redisOut = {1, 10};

    CHECK(TrafficReporter::format(snapshot) ==
          "totals: client_out=5 msgs/500 B (tick=3 msgs/300 B), "
          "client_in=2 msgs/20 B, redis_out=1 msgs/10 B");
}

TEST_CASE("TrafficReporter writes only when due and when traffic changed") {
    TrafficStats stats;
    const Logger logger("logs/traffic_test.log");
    const TrafficReporter::TimePoint start{};
    TrafficReporter reporter(stats, logger, 1000, start);

    stats.recordClientIn("a");
    CHECK_FALSE(reporter.maybeReport(start + milliseconds(999)));
    CHECK(reporter.maybeReport(start + milliseconds(1000)));
    // Next interval, nothing new.
    CHECK_FALSE(reporter.maybeReport(start + milliseconds(2000)));
    stats.recordRedisOut("b");
    CHECK_FALSE(reporter.maybeReport(start + milliseconds(2999)));
    CHECK(reporter.maybeReport(start + milliseconds(3000)));
    CHECK(reporter.reportCount() == 2);
}

TEST_CASE("TrafficReporter stays silent without traffic or when disabled") {
    TrafficStats stats;
    const Logger logger("logs/traffic_test.log");
    const TrafficReporter::TimePoint start{};

    TrafficReporter idle(stats, logger, 1000, start);
    CHECK_FALSE(idle.maybeReport(start + milliseconds(5000)));

    stats.recordClientIn("a");
    for (const int interval : {0, -1}) {
        TrafficReporter disabled(stats, logger, interval, start);
        CHECK_FALSE(disabled.maybeReport(start + milliseconds(100000)));
        CHECK(disabled.reportCount() == 0);
    }
}

TEST_CASE("WebSocketServer tick drives the traffic report in every role") {
    WebSocketServer server(std::make_unique<FakeUserRepository>());

    SUBCASE("monolith") {
        WebSocketServerTestPeer::setRole(server, ServerRole::Monolith);
    }
    SUBCASE("edge returns early but still reports") {
        WebSocketServerTestPeer::setRole(server, ServerRole::Edge);
    }

    WebSocketServerTestPeer::invokeTickWithDueReport(server);
    CHECK(WebSocketServerTestPeer::reportCount(server) == 1);
}
