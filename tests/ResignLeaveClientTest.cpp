#include "doctest.h"
#include "client/InboundMessageQueue.h"
#include "client/RemoteStateSource.h"
#include "protocol/StateDeserializer.h"

namespace {

std::string gameOverStateJson(const std::string& reason) {
    return std::string(R"({"type":"state","status":"ok","reason":")") + reason +
           R"(","gameOver":true,"board":[],"motions":[],"rests":[],"events":[]})";
}

}  // namespace

TEST_CASE("RemoteStateSource leave visibility and resign confirm gating") {
    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);
    source.setIdentity("alice", 1200);

    SUBCASE("lobby hides leave") {
        CHECK(source.phase() == client::MatchPhase::Lobby);
        CHECK_FALSE(source.isLeaveRoomVisible());
        CHECK_FALSE(source.requiresLeaveConfirmation());
        CHECK_FALSE(source.isSpectating());
    }

    SUBCASE("waiting room shows leave without confirmation") {
        queue.push(R"({"type":"room_waiting","code":"ABC123"})");
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::WaitingInRoom);
        CHECK(source.isLeaveRoomVisible());
        CHECK_FALSE(source.requiresLeaveConfirmation());
        CHECK_FALSE(source.isSpectating());
    }

    SUBCASE("seated player shows leave with confirmation") {
        queue.push(R"({"type":"welcome","color":"W"})");
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::Seated);
        CHECK(source.assignedColor() == 'W');
        CHECK(source.isLeaveRoomVisible());
        CHECK(source.requiresLeaveConfirmation());
        CHECK_FALSE(source.isSpectating());
    }

    SUBCASE("spectator shows leave without confirmation") {
        queue.push(R"({"type":"welcome","color":"?"})");
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::Seated);
        CHECK(source.assignedColor() == '?');
        CHECK(source.isLeaveRoomVisible());
        CHECK_FALSE(source.requiresLeaveConfirmation());
        CHECK(source.isSpectating());
    }

    SUBCASE("pending resign confirm flag does not change phase") {
        queue.push(R"({"type":"welcome","color":"B"})");
        source.advance(0);
        const client::MatchPhase before = source.phase();
        CHECK_FALSE(source.hasPendingResignConfirm());
        source.setPendingResignConfirm();
        CHECK(source.hasPendingResignConfirm());
        CHECK(source.phase() == before);
        source.clearPendingResignConfirm();
        CHECK_FALSE(source.hasPendingResignConfirm());
    }
}

TEST_CASE("RemoteStateSource resign and match_gone phase transitions") {
    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);
    source.setIdentity("alice", 1200);

    SUBCASE("you_resigned returns to Lobby with Play visible") {
        queue.push(R"({"type":"welcome","color":"W"})");
        source.advance(0);
        queue.push(gameOverStateJson("you_resigned"));
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::Lobby);
        CHECK(source.isPlayVisible());
        CHECK(source.assignedColor() == '?');
        CHECK(source.statusLine().find("You resigned") != std::string::npos);
        CHECK(source.bannerText() == "GAME OVER");
    }

    SUBCASE("opponent_resigned returns to Lobby with distinct status") {
        queue.push(R"({"type":"welcome","color":"B"})");
        source.advance(0);
        queue.push(gameOverStateJson("opponent_resigned"));
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::Lobby);
        CHECK(source.isPlayVisible());
        CHECK(source.statusLine().find("Opponent resigned") != std::string::npos);
        CHECK(source.statusLine().find("you win") != std::string::npos);
    }

    SUBCASE("disconnect_timeout stays distinct from opponent_resigned") {
        queue.push(R"({"type":"welcome","color":"W"})");
        source.advance(0);
        queue.push(gameOverStateJson("disconnect_timeout"));
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::Disconnected);
        CHECK(source.isPlayVisible());
        CHECK(source.statusLine().find("disconnect timeout") != std::string::npos);
    }

    SUBCASE("spectator match_gone returns to Lobby") {
        queue.push(R"({"type":"welcome","color":"?"})");
        source.advance(0);
        CHECK(source.isSpectating());
        queue.push(R"({"type":"error","reason":"match_gone"})");
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::Lobby);
        CHECK(source.isPlayVisible());
        CHECK(source.statusLine().find("Match ended") != std::string::npos);
    }

    SUBCASE("room_left still returns to Lobby") {
        queue.push(R"({"type":"room_waiting","code":"XYZ"})");
        source.advance(0);
        queue.push(R"({"type":"room_left"})");
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::Lobby);
        CHECK(source.isPlayVisible());
    }
}

namespace {

std::string wonStateJson(const std::string& reason, char winner) {
    return std::string(R"({"type":"state","status":"ok","reason":")") + reason +
           R"(","gameOver":true,"board":[],"motions":[],"rests":[],)" +
           R"("events":[{"type":"GameEnded","color":")" + winner + R"("}]})";
}

void welcome(client::InboundMessageQueue& queue,
             client::RemoteStateSource& source, char color) {
    queue.push(std::string(R"({"type":"welcome","color":")") + color +
               R"(","whiteUsername":"ann","blackUsername":"ben"})");
    source.advance(0);
}

}  // namespace

TEST_CASE("RemoteStateSource names the winner") {
    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);
    source.setIdentity("ann", 1200);

    SUBCASE("viewer, resignation") {
        welcome(queue, source, '?');
        REQUIRE(source.blackUsername() == "ben");
        queue.push(wonStateJson("player_resigned", 'B'));
        source.advance(0);
        CHECK(source.bannerText() == "BLACK WINS");
        CHECK(source.statusLine() ==
              "ben (Black) wins by resignation. Click Play or Room.");
    }

    SUBCASE("viewer, king captured") {
        welcome(queue, source, '?');
        queue.push(wonStateJson("tick", 'W'));
        source.advance(0);
        CHECK(source.bannerText() == "WHITE WINS");
        CHECK(source.statusLine() == "ann (White) wins. Click Play or Room.");
    }

    SUBCASE("players, king captured") {
        welcome(queue, source, 'W');
        std::string banner = "YOU WIN";
        std::string status = "You win!";
        char winner = 'W';
        SUBCASE("winner") {}
        SUBCASE("loser") {
            winner = 'B';
            banner = "YOU LOSE";
            status = "You lose.";
        }
        queue.push(wonStateJson("tick", winner));
        source.advance(0);
        CHECK(source.bannerText() == banner);
        CHECK(source.statusLine() == status + " Click Play for a new match.");
    }

    SUBCASE("a resigning player keeps the resignation wording") {
        welcome(queue, source, 'W');
        queue.push(wonStateJson("you_resigned", 'B'));
        source.advance(0);
        CHECK(source.bannerText() == "YOU LOSE");
        CHECK(source.statusLine().find("You resigned") != std::string::npos);
    }

    SUBCASE("match_gone after the result keeps the final screen") {
        welcome(queue, source, '?');
        queue.push(wonStateJson("player_resigned", 'B'));
        queue.push(R"({"type":"error","reason":"match_gone"})");
        source.advance(0);
        CHECK(source.phase() == client::MatchPhase::Lobby);
        CHECK(source.isPlayVisible());
        CHECK(source.isGameOver());
        CHECK(source.bannerText() == "BLACK WINS");
        CHECK(source.blackUsername() == "ben");
    }
}
