#include "doctest.h"
#include "client/InboundMessageQueue.h"
#include "client/RemoteStateSource.h"
#include "protocol/StateDeserializer.h"
#include "protocol/StateSerializer.h"

TEST_CASE("deserialize recoverable internal_error fields") {
    SUBCASE("full recoverable payload") {
        const std::string json =
            R"({"type":"error","reason":"internal_error","recoverable":true,"wasSeated":true,"matchId":42})";
        const protocol::RemoteMessage parsed =
            protocol::deserializeRemoteMessage(json);
        CHECK(parsed.kind == protocol::RemoteMessageKind::Error);
        CHECK(parsed.reason == "internal_error");
        CHECK(parsed.recoverable);
        CHECK(parsed.wasSeated);
        CHECK(parsed.errorMatchId == 42);
    }

    SUBCASE("ordinary error leaves recoverable false") {
        const std::string json =
            R"({"type":"error","reason":"match_not_found"})";
        const protocol::RemoteMessage parsed =
            protocol::deserializeRemoteMessage(json);
        CHECK(parsed.kind == protocol::RemoteMessageKind::Error);
        CHECK(parsed.reason == "match_not_found");
        CHECK_FALSE(parsed.recoverable);
        CHECK_FALSE(parsed.wasSeated);
        CHECK(parsed.errorMatchId == -1);
    }

    SUBCASE("serializer round-trip") {
        const std::string json =
            protocol::serializeRecoverableInternalErrorJson(false, -1);
        const protocol::RemoteMessage parsed =
            protocol::deserializeRemoteMessage(json);
        CHECK(parsed.reason == "internal_error");
        CHECK(parsed.recoverable);
        CHECK_FALSE(parsed.wasSeated);
        CHECK(parsed.errorMatchId == -1);
    }
}

TEST_CASE("welcome seat names and ratings round-trip") {
    const std::string json =
        protocol::serializeWelcomeJson('W', "alice", 1200, "bob", 1216);
    const protocol::RemoteMessage parsed =
        protocol::deserializeRemoteMessage(json);
    CHECK(parsed.kind == protocol::RemoteMessageKind::Welcome);
    CHECK(parsed.welcome.color == 'W');
    CHECK(parsed.welcome.whiteUsername == "alice");
    CHECK(parsed.welcome.whiteRating == 1200);
    CHECK(parsed.welcome.blackUsername == "bob");
    CHECK(parsed.welcome.blackRating == 1216);
    CHECK(parsed.welcome.roomId.empty());
    CHECK(parsed.welcome.sessionTicket.empty());
}

TEST_CASE("welcome session ticket fields round-trip") {
    const std::string json = protocol::serializeWelcomeJson(
        'W', "alice", 1200, "bob", 1210, "3", 42, "42.3.9.nonce.mac");
    const protocol::RemoteMessage parsed =
        protocol::deserializeRemoteMessage(json);
    CHECK(parsed.kind == protocol::RemoteMessageKind::Welcome);
    CHECK(parsed.welcome.roomId == "3");
    CHECK(parsed.welcome.userId == 42);
    CHECK(parsed.welcome.sessionTicket == "42.3.9.nonce.mac");

    const std::string bound = protocol::serializeRoomBoundJson("3");
    const protocol::RemoteMessage boundParsed =
        protocol::deserializeRemoteMessage(bound);
    CHECK(boundParsed.kind == protocol::RemoteMessageKind::RoomBound);
    CHECK(boundParsed.welcome.roomId == "3");
}

TEST_CASE("game-over state carries updated ELO ratings") {
    // Minimal game-over payload with post-match ratings (no real board needed).
    const std::string json =
        R"({"type":"state","status":"ok","reason":"opponent_resigned","gameOver":true,)"
        R"("board":[],"motions":[],"rests":[],"events":[],)"
        R"("whiteRating":1184,"blackRating":1216})";
    const protocol::RemoteMessage parsed =
        protocol::deserializeRemoteMessage(json);
    CHECK(parsed.kind == protocol::RemoteMessageKind::State);
    CHECK(parsed.state.gameOver);
    CHECK(parsed.state.hasRatings);
    CHECK(parsed.state.whiteRating == 1184);
    CHECK(parsed.state.blackRating == 1216);

    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);
    source.setIdentity("alice", 1200);
    queue.push(protocol::serializeWelcomeJson('W', "alice", 1200, "bob", 1200));
    source.advance(0);
    CHECK(source.whiteRating() == 1200);
    CHECK(source.rating() == 1200);

    queue.push(json);
    source.advance(0);
    CHECK(source.whiteRating() == 1184);
    CHECK(source.blackRating() == 1216);
    CHECK(source.rating() == 1184);
}

TEST_CASE("RemoteStateSource caches seat labels from welcome") {
    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);
    source.setIdentity("alice", 1200);

    queue.push(protocol::serializeWelcomeJson('B', "alice", 1200, "bob", 1300));
    source.advance(0);

    CHECK(source.phase() == client::MatchPhase::Seated);
    CHECK(source.whiteUsername() == "alice");
    CHECK(source.whiteRating() == 1200);
    CHECK(source.blackUsername() == "bob");
    CHECK(source.blackRating() == 1300);

    queue.push(R"({"type":"room_left"})");
    source.advance(0);
    CHECK(source.whiteUsername().empty());
    CHECK(source.blackUsername().empty());
    CHECK(source.whiteRating() == 0);
    CHECK(source.blackRating() == 0);
}

TEST_CASE("RemoteStateSource room_bound updates status") {
    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);
    source.setIdentity("alice", 1200);

    queue.push(protocol::serializeWelcomeJson('W', "alice", 1200, "bob", 1300, "3",
                                              42, "42.3.9.nonce.mac"));
    source.advance(0);
    CHECK(source.phase() == client::MatchPhase::Seated);

    queue.push(protocol::serializeRoomBoundJson("3"));
    source.advance(0);
    CHECK(source.statusLine().find("Room bound") != std::string::npos);
}

TEST_CASE("RemoteStateSource pending internal_error flag") {
    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);
    source.setIdentity("alice", 1200);

    const client::MatchPhase phaseBefore = source.phase();
    const std::string statusBefore = source.statusLine();

    queue.push(protocol::serializeRecoverableInternalErrorJson(true, 9));
    source.advance(0);

    CHECK(source.hasPendingInternalError());
    CHECK(source.pendingInternalError().wasSeated);
    CHECK(source.pendingInternalError().matchId == 9);
    CHECK(source.phase() == phaseBefore);
    CHECK(source.statusLine() == statusBefore);

    source.clearPendingInternalError();
    CHECK_FALSE(source.hasPendingInternalError());

    queue.push(R"({"type":"error","reason":"wrong_color"})");
    source.advance(0);
    CHECK_FALSE(source.hasPendingInternalError());
    CHECK(source.statusLine().find("wrong_color") != std::string::npos);
}
