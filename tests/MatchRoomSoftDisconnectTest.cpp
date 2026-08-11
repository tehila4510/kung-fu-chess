#include "doctest.h"
#include "server/MatchRoom.h"

#include "FakeUserRepository.h"
#include "auth/UserService.h"
#include "bus/MoveLogSubscriber.h"
#include "bus/SoundSubscriber.h"

#include <chrono>
#include <memory>
#include <optional>
#include <sstream>

namespace {

ConnectionHdl makeHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}

}  // namespace

TEST_CASE("MatchRoom soft-disconnect rebind and double-disconnect") {
    FakeUserRepository repo;
    UserService users(repo);
    std::ostringstream moveLog;
    std::ostringstream soundOut;
    MoveLogSubscriber moveLogSub(moveLog);
    SoundSubscriber soundSub("assets/sounds", soundOut);

    MatchRoom room(1, users, &moveLogSub, &soundSub);
    std::shared_ptr<void> aliveW;
    std::shared_ptr<void> aliveB;
    std::shared_ptr<void> aliveW2;
    ConnectionHdl white = makeHdl(aliveW);
    ConnectionHdl black = makeHdl(aliveB);
    room.seatPlayers(white, "alice", 1, 1500, black, "bob", 2, 1500);

    const auto now = std::chrono::steady_clock::now();

    SUBCASE("markDisconnected freezes seat and allows userId rebind") {
        CHECK(room.markDisconnected(white, now) == MarkDisconnectResult::SoftMarked);
        CHECK(room.hasSeatAwaitingReconnect());
        CHECK_FALSE(room.isWhiteConnected());
        CHECK(room.isBlackConnected());
        CHECK(room.remainingConnectedColor() == 'B');

        ConnectionHdl white2 = makeHdl(aliveW2);
        const SeatRebindInfo rebound = room.tryRebindSeat(1, white2, now);
        CHECK(rebound.ok);
        CHECK(rebound.color == 'W');
        CHECK(rebound.hasOpponent);
        CHECK_FALSE(room.hasSeatAwaitingReconnect());
        CHECK(room.isWhiteConnected());
    }

    SUBCASE("rebind rejected after deadline") {
        CHECK(room.markDisconnected(white, now) == MarkDisconnectResult::SoftMarked);
        const auto later = now + std::chrono::milliseconds(
                               MatchRoom::reconnectTimeoutMs() + 1);
        ConnectionHdl white2 = makeHdl(aliveW2);
        const SeatRebindInfo rebound = room.tryRebindSeat(1, white2, later);
        CHECK_FALSE(rebound.ok);
        CHECK(room.hasSeatAwaitingReconnect());
    }

    SUBCASE("second disconnect is DoubleDisconnect") {
        CHECK(room.markDisconnected(white, now) == MarkDisconnectResult::SoftMarked);
        CHECK(room.markDisconnected(black, now) ==
              MarkDisconnectResult::DoubleDisconnect);
    }

    SUBCASE("spectator handle is NotASeat and never starts reconnect") {
        std::shared_ptr<void> aliveS;
        ConnectionHdl spectator = makeHdl(aliveS);
        room.addSpectator(spectator);
        CHECK(room.markDisconnected(spectator, now) ==
              MarkDisconnectResult::NotASeat);
        CHECK_FALSE(room.hasSeatAwaitingReconnect());
        CHECK(room.isWhiteConnected());
        CHECK(room.isBlackConnected());
        CHECK(room.removeSpectator(spectator));
        CHECK(room.spectators().empty());
    }

    SUBCASE("addSpectator is idempotent for the same handle") {
        std::shared_ptr<void> aliveS;
        ConnectionHdl spectator = makeHdl(aliveS);
        room.addSpectator(spectator);
        room.addSpectator(spectator);
        CHECK(room.spectators().size() == 1);
        CHECK(room.removeSpectator(spectator));
        CHECK_FALSE(room.removeSpectator(spectator));
        CHECK(room.spectators().empty());
    }

    SUBCASE("force endGame publishes once and sets gameOver") {
        users.loginOrRegister("alice", "x");
        users.loginOrRegister("bob", "x");
        room.session().endGame('B', "disconnect_timeout");
        CHECK(room.session().engine().isGameOver());
        room.session().endGame('B', "disconnect_timeout");
        CHECK(room.session().engine().isGameOver());
    }

    SUBCASE("second disconnect after rebind resets the reconnect deadline") {
        CHECK(room.markDisconnected(white, now) == MarkDisconnectResult::SoftMarked);
        const auto almostExpired =
            now + std::chrono::milliseconds(MatchRoom::reconnectTimeoutMs() - 500);
        ConnectionHdl white2 = makeHdl(aliveW2);
        REQUIRE(room.tryRebindSeat(1, white2, almostExpired).ok);

        const auto secondDisconnectAt = almostExpired;
        CHECK(room.markDisconnected(white2, secondDisconnectAt) ==
              MarkDisconnectResult::SoftMarked);
        // Old remaining time would already be ~0; a reset deadline should still
        // show nearly the full 20s window from the second disconnect.
        const auto shortlyAfter = secondDisconnectAt + std::chrono::milliseconds(200);
        const std::optional<int> remaining =
            room.flooredSecondsRemaining(shortlyAfter);
        REQUIRE(remaining.has_value());
        CHECK(*remaining >= 19);
        CHECK_FALSE(room.reconnectDeadlineExpired(shortlyAfter));

        const auto afterFullWindow =
            secondDisconnectAt +
            std::chrono::milliseconds(MatchRoom::reconnectTimeoutMs() + 1);
        CHECK(room.reconnectDeadlineExpired(afterFullWindow));
    }

    SUBCASE("endGame disconnect_timeout updates ELO via RatingSubscriber") {
        users.loginOrRegister("alice", "x");
        users.loginOrRegister("bob", "x");
        const int aliceBefore = users.loginOrRegister("alice", "x").rating;
        const int bobBefore = users.loginOrRegister("bob", "x").rating;
        room.session().endGame('B', "disconnect_timeout");
        const int aliceAfter = users.loginOrRegister("alice", "x").rating;
        const int bobAfter = users.loginOrRegister("bob", "x").rating;
        CHECK(bobAfter > bobBefore);
        CHECK(aliceAfter < aliceBefore);
    }

    SUBCASE("double-disconnect does not publish GameEnded or change ELO") {
        users.loginOrRegister("alice", "x");
        users.loginOrRegister("bob", "x");
        const int aliceBefore = users.loginOrRegister("alice", "x").rating;
        const int bobBefore = users.loginOrRegister("bob", "x").rating;
        CHECK(room.markDisconnected(white, now) == MarkDisconnectResult::SoftMarked);
        CHECK(room.markDisconnected(black, now) ==
              MarkDisconnectResult::DoubleDisconnect);
        CHECK_FALSE(room.session().engine().isGameOver());
        CHECK(users.loginOrRegister("alice", "x").rating == aliceBefore);
        CHECK(users.loginOrRegister("bob", "x").rating == bobBefore);
    }
}

TEST_CASE("MatchRoom rebind matches userId not display username") {
    FakeUserRepository repo;
    UserService users(repo);
    std::ostringstream moveLog;
    std::ostringstream soundOut;
    MoveLogSubscriber moveLogSub(moveLog);
    SoundSubscriber soundSub("assets/sounds", soundOut);

    MatchRoom room(1, users, &moveLogSub, &soundSub);
    std::shared_ptr<void> aliveW;
    std::shared_ptr<void> aliveB;
    std::shared_ptr<void> aliveW2;
    ConnectionHdl white = makeHdl(aliveW);
    ConnectionHdl black = makeHdl(aliveB);
    // Display strings are not the match key; seat ids 42/43 are.
    room.seatPlayers(white, "alice", 42, 1500, black, "bob", 43, 1500);

    const auto now = std::chrono::steady_clock::now();
    REQUIRE(room.markDisconnected(white, now) == MarkDisconnectResult::SoftMarked);

    ConnectionHdl white2 = makeHdl(aliveW2);
    CHECK_FALSE(room.tryRebindSeat(99, white2, now).ok);
    CHECK(room.hasSeatAwaitingReconnect());

    const SeatRebindInfo rebound = room.tryRebindSeat(42, white2, now);
    CHECK(rebound.ok);
    CHECK(rebound.color == 'W');
    CHECK_FALSE(room.hasSeatAwaitingReconnect());
    CHECK(room.whiteUser() == "alice");
    CHECK(room.whiteUserId() == 42);
}
