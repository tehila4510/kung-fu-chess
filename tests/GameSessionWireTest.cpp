#include "doctest.h"
#include "protocol/CommandParser.h"
#include "server/GameSession.h"

TEST_CASE("GameSession rejects wire WAIT") {
    GameSession session;
    const long long clockBefore = session.engine().elapsedMs();

    SUBCASE("white WAIT 100 is wait_not_allowed") {
        const SessionResult result = session.handleCommand('W', "WAIT 100");
        CHECK_FALSE(result.accepted);
        CHECK(result.reason == "wait_not_allowed");
        CHECK(session.engine().elapsedMs() == clockBefore);
    }

    SUBCASE("black WAIT 100 is wait_not_allowed") {
        const SessionResult result = session.handleCommand('B', "WAIT 100");
        CHECK_FALSE(result.accepted);
        CHECK(result.reason == "wait_not_allowed");
        CHECK(session.engine().elapsedMs() == clockBefore);
    }

    SUBCASE("WAIT at max parse bound still rejected by session") {
        const std::string line =
            "WAIT " + std::to_string(protocol::kMaxWireWaitMs);
        const SessionResult result = session.handleCommand('W', line);
        CHECK_FALSE(result.accepted);
        CHECK(result.reason == "wait_not_allowed");
        CHECK(session.engine().elapsedMs() == clockBefore);
    }

    SUBCASE("white move still accepted") {
        const SessionResult result = session.handleCommand('W', "WMe2e4");
        CHECK(result.accepted);
        CHECK(result.reason == "ok");
    }
}

TEST_CASE("parseWireCommand WAIT upper bound") {
    constexpr int kRows = 8;
    constexpr int kCols = 8;

    SUBCASE("WAIT 999999 is wait_too_long") {
        const auto parsed = protocol::parseWireCommand("WAIT 999999", kRows, kCols);
        CHECK_FALSE(parsed.ok);
        CHECK(parsed.error == "wait_too_long");
    }

    SUBCASE("WAIT at kMaxWireWaitMs parses ok") {
        const std::string line =
            "WAIT " + std::to_string(protocol::kMaxWireWaitMs);
        const auto parsed = protocol::parseWireCommand(line, kRows, kCols);
        REQUIRE(parsed.ok);
        CHECK(parsed.command.kind == protocol::WireCommandKind::Wait);
        CHECK(parsed.command.waitMs == protocol::kMaxWireWaitMs);
    }

    SUBCASE("WAIT just over cap is wait_too_long") {
        const std::string line =
            "WAIT " + std::to_string(protocol::kMaxWireWaitMs + 1);
        const auto parsed = protocol::parseWireCommand(line, kRows, kCols);
        CHECK_FALSE(parsed.ok);
        CHECK(parsed.error == "wait_too_long");
    }
}
