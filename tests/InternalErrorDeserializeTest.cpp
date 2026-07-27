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
