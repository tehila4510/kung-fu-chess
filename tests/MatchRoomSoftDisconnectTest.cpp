#include "doctest.h"
#include "server/MatchRoom.h"

#include "auth/UserRepository.h"
#include "auth/UserService.h"
#include "bus/MoveLogSubscriber.h"
#include "bus/SoundSubscriber.h"

#include <chrono>
#include <memory>
#include <sstream>

namespace {

ConnectionHdl makeHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}

}  // namespace

TEST_CASE("MatchRoom soft-disconnect rebind and double-disconnect") {
    UserRepository repo(":memory:");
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
    room.seatPlayers(white, "alice", black, "bob");

    const auto now = std::chrono::steady_clock::now();

    SUBCASE("markDisconnected freezes seat and allows username rebind") {
        CHECK(room.markDisconnected(white, now) == MarkDisconnectResult::SoftMarked);
        CHECK(room.hasSeatAwaitingReconnect());
        CHECK_FALSE(room.isWhiteConnected());
        CHECK(room.isBlackConnected());
        CHECK(room.remainingConnectedColor() == 'B');

        ConnectionHdl white2 = makeHdl(aliveW2);
        const SeatRebindInfo rebound = room.tryRebindSeat("alice", white2, now);
        CHECK(rebound.ok);
        CHECK(rebound.color == 'W');
        CHECK(rebound.hasOpponent);
        CHECK_FALSE(room.hasSeatAwaitingReconnect());
        CHECK(room.isWhiteConnected());
    }

    SUBCASE("rebind rejected after deadline") {
        CHECK(room.markDisconnected(white, now) == MarkDisconnectResult::SoftMarked);
        const auto later = now + std::chrono::milliseconds(
                               MatchRoom::kReconnectTimeoutMs + 1);
        ConnectionHdl white2 = makeHdl(aliveW2);
        const SeatRebindInfo rebound = room.tryRebindSeat("alice", white2, later);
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
}
