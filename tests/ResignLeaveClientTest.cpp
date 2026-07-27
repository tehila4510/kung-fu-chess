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
