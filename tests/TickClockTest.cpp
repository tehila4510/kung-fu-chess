#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"
#include "server/TickClock.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

using std::chrono::microseconds;
using std::chrono::milliseconds;

class ProgressRecordingTransport : public IClientTransport {
    std::vector<double>& progress_;

public:
    explicit ProgressRecordingTransport(std::vector<double>& progress)
        : progress_(progress) {}

    bool send(ConnectionHdl /*hdl*/, const std::string& payload) override {
        const nlohmann::json root = nlohmann::json::parse(payload);
        if (root.value("reason", "") == "tick" && !root["motions"].empty()) {
            progress_.push_back(root["motions"][0]["progress"].get<double>());
        }
        return true;
    }
};

}  // namespace

TEST_CASE("TickClock reports the time that really passed") {
    TickClock clock;
    const TickClock::TimePoint start{};

    CHECK(clock.elapsedMs(start) == 0);

    SUBCASE("a late tick reports the full delay") {
        CHECK(clock.elapsedMs(start + milliseconds(62)) == 62);
        CHECK(clock.elapsedMs(start + milliseconds(112)) == 50);
    }

    SUBCASE("sub-millisecond remainders add up") {
        CHECK(clock.elapsedMs(start + microseconds(62500)) == 62);
        CHECK(clock.elapsedMs(start + microseconds(125000)) == 63);
    }

    SUBCASE("calls less than a millisecond apart are not lost") {
        CHECK(clock.elapsedMs(start + microseconds(600)) == 0);
        CHECK(clock.elapsedMs(start + microseconds(1200)) == 1);
    }

    SUBCASE("two calls at the same moment") {
        CHECK(clock.elapsedMs(start + milliseconds(50)) == 50);
        CHECK(clock.elapsedMs(start + milliseconds(50)) == 0);
    }

    SUBCASE("an earlier time does not move the clock back") {
        CHECK(clock.elapsedMs(start + milliseconds(100)) == 100);
        CHECK(clock.elapsedMs(start + milliseconds(40)) == 0);
        CHECK(clock.elapsedMs(start + milliseconds(150)) == 50);
    }

    SUBCASE("a long stall is reported without a cap") {
        CHECK(clock.elapsedMs(start + milliseconds(30000)) == 30000);
    }
}

TEST_CASE("A server tick advances games by the elapsed time") {
    std::vector<double> progress;
    WebSocketServer server(
        std::make_unique<FakeUserRepository>(), nullptr,
        std::make_unique<ProgressRecordingTransport>(progress));
    ConnectionRegistry& registry = WebSocketServerTestPeer::registry(server);

    std::shared_ptr<void> aliveA;
    std::shared_ptr<void> aliveB;
    const ConnectionHdl a = makeTestHdl(aliveA);
    const ConnectionHdl b = makeTestHdl(aliveB);
    registry.registerConnection(a);
    registry.setAuthenticated(a, "alice", 1200, 1);
    registry.registerConnection(b);
    registry.setAuthenticated(b, "bob", 1200, 2);
    WebSocketServerTestPeer::setRole(server, ServerRole::Monolith);
    WebSocketServerTestPeer::invokeOnMessage(server, a, "CREATE_ROOM clock1");
    WebSocketServerTestPeer::invokeOnMessage(server, b, "JOIN_ROOM clock1");
    // Two cells: 2000 ms of travel.
    WebSocketServerTestPeer::invokeOnMessage(server, a, "WMe2e4");

    WebSocketServerTestPeer::invokeTickWithDueReport(server);
    REQUIRE_FALSE(progress.empty());
    CHECK(progress.back() < 0.05);

    std::this_thread::sleep_for(milliseconds(200));
    progress.clear();
    WebSocketServerTestPeer::invokeTickWithDueReport(server);
    REQUIRE_FALSE(progress.empty());
    // At least 200 of 2000 ms; a fixed 50 ms step would give 0.05.
    CHECK(progress.back() >= 0.099);
}
