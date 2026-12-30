#include "doctest.h"
#include "FakeUserRepository.h"
#include "protocol/StateDeserializer.h"
#include "server/RoomManager.h"
#include "server/redis/GameAllocator.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"

#include <algorithm>
#include <chrono>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

using std::chrono::milliseconds;
using TimePoint = std::chrono::steady_clock::time_point;

// One private match: alice (White, userId 1) against bob (Black, userId 2).
// All times are offsets from `start`, so no test waits.
struct MatchFixture {
    FakeUserRepository repo;
    UserService users{repo};
    ConnectionRegistry registry;
    std::ostringstream moveLog;
    std::ostringstream soundOut;
    InMemorySessionTicketStore ticketStore;
    SessionTicketService tickets{"test-session-ticket-secret", ticketStore};
    InMemoryRoutingStore routing;
    GameAllocator allocator{routing};
    RoomManager rooms{registry, users,   tickets,        routing, allocator,
                      moveLog,  "assets/sounds", soundOut};
    std::shared_ptr<void> aliveA = std::make_shared<int>(0);
    std::shared_ptr<void> aliveB = std::make_shared<int>(0);
    ConnectionHdl white = aliveA;
    ConnectionHdl black = aliveB;
    TimePoint start;

    MatchFixture() {
        routing.registerContainer("test-container");
        users.loginOrRegister("alice", "x");
        users.loginOrRegister("bob", "x");
        registry.registerConnection(white);
        registry.setAuthenticated(white, "alice", 1200, 1);
        registry.registerConnection(black);
        registry.setAuthenticated(black, "bob", 1200, 2);
        REQUIRE(rooms.createWaitingRoom(white, "clk1").errorReason.empty());
        REQUIRE(rooms.joinWaitingRoom(black, "clk1").errorReason.empty());
        start = std::chrono::steady_clock::now();
    }

    TimePoint at(int ms) const { return start + milliseconds(ms); }

    protocol::RemoteStatePayload command(ConnectionHdl hdl,
                                         const std::string& line, int ms) {
        const RoomCommandResult result =
            rooms.handleSeatedCommand(hdl, line, at(ms));
        REQUIRE(result.errorReason.empty());
        return firstState(result.messages);
    }

    protocol::RemoteStatePayload tick(int ms) {
        return firstState(rooms.tickAll(at(ms)));
    }

    static protocol::RemoteStatePayload firstState(
        const std::vector<OutboundMessage>& messages) {
        for (const OutboundMessage& message : messages) {
            const protocol::RemoteMessage parsed =
                protocol::deserializeRemoteMessage(message.payload);
            if (parsed.kind == protocol::RemoteMessageKind::State) {
                return parsed.state;
            }
        }
        FAIL("no state message");
        return {};
    }
};

long countOf(const protocol::RemoteStatePayload& state, GameEventType type) {
    return std::count_if(
        state.events.begin(), state.events.end(),
        [type](const GameEvent& event) { return event.type == type; });
}

}  // namespace

TEST_CASE("A command sees pieces that arrived since the last tick") {
    MatchFixture f;
    f.command(f.white, "WMe2e4", 0);

    // No tick in between: the command itself must land the 2000 ms move.
    const auto state = f.command(f.black, "BMe7e5", 2100);

    CHECK(state.status == "ok");
    CHECK(state.snapshot.cells[4][4] == "wP");
    CHECK(state.snapshot.cells[6][4] == ".");
    REQUIRE(state.motions.size() == 1);
    CHECK(state.motions[0].piece == "bP");
    CHECK(state.motions[0].progress == doctest::Approx(0.0));
}

TEST_CASE("A move issued between ticks only gets the time after it") {
    MatchFixture f;
    f.command(f.white, "WMe2e4", 10000);

    const auto state = f.tick(10100);

    REQUIRE(state.motions.size() == 1);
    CHECK(state.motions[0].progress == doctest::Approx(0.05));
}

TEST_CASE("A rejected seat check does not advance the room") {
    MatchFixture f;
    f.command(f.white, "WMe2e4", 1000);

    CHECK(f.rooms.handleSeatedCommandByUserId("1", 99, "WMd2d4", f.at(9000))
              .errorReason == "not_seated");
    const auto state = f.tick(1100);

    REQUIRE(state.motions.size() == 1);
    CHECK(state.motions[0].progress == doctest::Approx(0.05));
}

TEST_CASE("A capture resolved by a command is reported exactly once") {
    MatchFixture f;
    f.command(f.white, "WMe2e4", 0);
    f.command(f.black, "BMd7d5", 0);
    f.tick(2100);
    f.tick(4700);
    f.command(f.white, "WMe4d5", 4700);

    const auto state = f.command(f.black, "BMg8f6", 6000);

    CHECK(state.status == "ok");
    CHECK(countOf(state, GameEventType::PieceCaptured) == 1);
    CHECK(countOf(state, GameEventType::ScoreUpdated) == 1);
    CHECK(countOf(state, GameEventType::MoveMade) == 1);
    // The arrival events come before the event of the command itself.
    REQUIRE_FALSE(state.events.empty());
    CHECK((state.events.front().type == GameEventType::PieceCaptured));
    CHECK((state.events.back().type == GameEventType::MoveMade));
    CHECK(countOf(f.tick(6050), GameEventType::PieceCaptured) == 0);
}

TEST_CASE("A king captured just before a command ends the match") {
    MatchFixture f;
    f.command(f.white, "WMf2f4", 0);
    f.command(f.black, "BMe7e5", 0);
    f.tick(2100);
    f.command(f.white, "WMe1h4", 2200);
    f.tick(5300);
    f.tick(7900);
    f.command(f.white, "WMh4d8", 7900);

    const auto state = f.command(f.black, "BMg8f6", 12000);

    CHECK(state.status == "rejected");
    CHECK(state.reason == "game_over");
    CHECK(state.gameOver);
    CHECK(countOf(state, GameEventType::GameEnded) == 1);
    CHECK(f.registry.getClient(f.white)->matchId == -1);
    CHECK(f.registry.getClient(f.black)->matchId == -1);
}
