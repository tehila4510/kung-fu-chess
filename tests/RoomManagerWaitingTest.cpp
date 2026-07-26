#include "doctest.h"
#include "server/RoomManager.h"

#include "auth/UserRepository.h"
#include "auth/UserService.h"
#include "protocol/StateDeserializer.h"
#include "protocol/StateSerializer.h"

#include <chrono>
#include <memory>
#include <sstream>
#include <string>

namespace {

ConnectionHdl makeHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}

void auth(ConnectionRegistry& registry, ConnectionHdl hdl, const std::string& user,
          int rating) {
    registry.registerConnection(hdl);
    registry.setAuthenticated(hdl, user, rating);
}

std::string roomWaitingCode(const std::vector<OutboundMessage>& messages) {
    for (const auto& message : messages) {
        const protocol::RemoteMessage parsed =
            protocol::deserializeRemoteMessage(message.payload);
        if (parsed.kind == protocol::RemoteMessageKind::RoomWaiting) {
            return parsed.roomWaiting.code;
        }
    }
    return {};
}

bool payloadHasKind(const std::vector<OutboundMessage>& messages,
                    protocol::RemoteMessageKind kind) {
    for (const auto& message : messages) {
        if (protocol::deserializeRemoteMessage(message.payload).kind == kind) {
            return true;
        }
    }
    return false;
}

bool sameHdl(ConnectionHdl a, ConnectionHdl b) {
    return !a.owner_before(b) && !b.owner_before(a);
}

bool messagesContainFor(const std::vector<OutboundMessage>& messages,
                        ConnectionHdl hdl, protocol::RemoteMessageKind kind) {
    for (const auto& message : messages) {
        if (!sameHdl(message.hdl, hdl)) {
            continue;
        }
        if (protocol::deserializeRemoteMessage(message.payload).kind == kind) {
            return true;
        }
    }
    return false;
}

struct RoomFixture {
    UserRepository repo{":memory:"};
    UserService users{repo};
    ConnectionRegistry registry;
    std::ostringstream moveLog;
    std::ostringstream soundOut;
    RoomManager rooms{registry, users, moveLog, "assets/sounds", soundOut};

    std::shared_ptr<void> aliveA;
    std::shared_ptr<void> aliveB;
    std::shared_ptr<void> aliveC;
    std::shared_ptr<void> aliveD;
    ConnectionHdl host = makeHdl(aliveA);
    ConnectionHdl guest = makeHdl(aliveB);
    ConnectionHdl third = makeHdl(aliveC);
    ConnectionHdl fourth = makeHdl(aliveD);

    RoomFixture() {
        auth(registry, host, "alice", 1500);
        auth(registry, guest, "bob", 1510);
        auth(registry, third, "carol", 1520);
        auth(registry, fourth, "dave", 1530);
    }
};

}  // namespace

TEST_CASE("protocol room_waiting and room_left round-trip") {
    const std::string waitingJson = protocol::serializeRoomWaitingJson("AB12XY");
    const protocol::RemoteMessage waiting =
        protocol::deserializeRemoteMessage(waitingJson);
    CHECK(waiting.kind == protocol::RemoteMessageKind::RoomWaiting);
    CHECK(waiting.roomWaiting.code == "AB12XY");

    const std::string leftJson = protocol::serializeRoomLeftJson();
    const protocol::RemoteMessage left =
        protocol::deserializeRemoteMessage(leftJson);
    CHECK(left.kind == protocol::RemoteMessageKind::RoomLeft);
}

TEST_CASE("RoomManager happy paths") {
    RoomFixture f;

    SUBCASE("create with code then leave returns to Authenticated") {
        const RoomCommandResult created = f.rooms.createWaitingRoom(f.host, "party1");
        CHECK(created.errorReason.empty());
        CHECK(payloadHasKind(created.messages,
                             protocol::RemoteMessageKind::RoomWaiting));
        CHECK(roomWaitingCode(created.messages) == "PARTY1");
        CHECK(f.registry.getClient(f.host)->state == ClientState::WaitingInRoom);
        CHECK(f.registry.getClient(f.host)->roomCode == "PARTY1");

        const RoomCommandResult left = f.rooms.cancelWaitingRoom(f.host);
        CHECK(left.errorReason.empty());
        CHECK(payloadHasKind(left.messages, protocol::RemoteMessageKind::RoomLeft));
        CHECK(f.registry.getClient(f.host)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.host)->roomCode.empty());
    }

    SUBCASE("create with empty code generates a valid shareable code") {
        const RoomCommandResult created = f.rooms.createWaitingRoom(f.host, "");
        CHECK(created.errorReason.empty());
        const std::string code = roomWaitingCode(created.messages);
        CHECK(code.size() == 6);
        CHECK(f.registry.getClient(f.host)->roomCode == code);

        const RoomCommandResult joined = f.rooms.joinWaitingRoom(f.guest, code);
        CHECK(joined.errorReason.empty());
        CHECK(payloadHasKind(joined.messages, protocol::RemoteMessageKind::Welcome));
    }

    SUBCASE("join is case-insensitive and seats White then Black") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "AbC_9").errorReason.empty());
        const RoomCommandResult joined = f.rooms.joinWaitingRoom(f.guest, "abc_9");
        CHECK(joined.errorReason.empty());
        CHECK(f.registry.getClient(f.host)->state == ClientState::Seated);
        CHECK(f.registry.getClient(f.guest)->state == ClientState::Seated);
        CHECK(f.registry.getClient(f.host)->color == 'W');
        CHECK(f.registry.getClient(f.guest)->color == 'B');
    }

    SUBCASE("code can be reused after LEAVE") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "reuse").errorReason.empty());
        REQUIRE(f.rooms.cancelWaitingRoom(f.host).errorReason.empty());
        const RoomCommandResult again = f.rooms.createWaitingRoom(f.host, "reuse");
        CHECK(again.errorReason.empty());
        CHECK(roomWaitingCode(again.messages) == "REUSE");
    }
}

TEST_CASE("RoomManager reject matrix and validation") {
    RoomFixture f;

    SUBCASE("viewer_cannot_play on CREATE and JOIN") {
        std::shared_ptr<void> aliveV;
        ConnectionHdl viewer = makeHdl(aliveV);
        f.registry.registerConnection(viewer);
        f.registry.setViewer(viewer, "v", 1200);
        CHECK(f.rooms.createWaitingRoom(viewer, "room1").errorReason ==
              "viewer_cannot_play");
        CHECK(f.rooms.joinWaitingRoom(viewer, "room1").errorReason ==
              "viewer_cannot_play");
    }

    SUBCASE("already_searching when Queued") {
        f.registry.setQueued(f.guest);
        CHECK(f.rooms.createWaitingRoom(f.guest, "q1").errorReason ==
              "already_searching");
        CHECK(f.rooms.joinWaitingRoom(f.guest, "q1").errorReason ==
              "already_searching");
    }

    SUBCASE("already_in_room when WaitingInRoom") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "wait1").errorReason.empty());
        CHECK(f.rooms.createWaitingRoom(f.host, "wait2").errorReason ==
              "already_in_room");
        CHECK(f.rooms.joinWaitingRoom(f.host, "wait1").errorReason ==
              "already_in_room");
    }

    SUBCASE("not_authenticated for PendingAuth") {
        std::shared_ptr<void> aliveP;
        ConnectionHdl pending = makeHdl(aliveP);
        f.registry.registerConnection(pending);
        CHECK(f.rooms.createWaitingRoom(pending, "x").errorReason ==
              "not_authenticated");
        CHECK(f.rooms.joinWaitingRoom(pending, "x").errorReason ==
              "not_authenticated");
    }

    SUBCASE("invalid_room_code on CREATE") {
        CHECK(f.rooms.createWaitingRoom(f.host, "ab").errorReason ==
              "invalid_room_code");
        CHECK(f.rooms.createWaitingRoom(f.host, "this_code_is_way_too_long")
                  .errorReason == "invalid_room_code");
        CHECK(f.rooms.createWaitingRoom(f.host, "bad-code!").errorReason ==
              "invalid_room_code");
    }

    SUBCASE("invalid_room_code on JOIN") {
        CHECK(f.rooms.joinWaitingRoom(f.guest, "").errorReason ==
              "invalid_room_code");
        CHECK(f.rooms.joinWaitingRoom(f.guest, "xy").errorReason ==
              "invalid_room_code");
        CHECK(f.rooms.joinWaitingRoom(f.guest, "bad code").errorReason ==
              "invalid_room_code");
    }

    SUBCASE("room_code_taken against waiting room") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "dupe").errorReason.empty());
        CHECK(f.rooms.createWaitingRoom(f.guest, "dupe").errorReason ==
              "room_code_taken");
        CHECK(f.registry.getClient(f.guest)->state == ClientState::Authenticated);
    }

    SUBCASE("room_not_found for unknown code") {
        CHECK(f.rooms.joinWaitingRoom(f.guest, "nosuch").errorReason ==
              "room_not_found");
    }

    SUBCASE("JOIN on live coded match seats Viewer spectator") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "full1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "full1").errorReason.empty());
        const RoomCommandResult spectated =
            f.rooms.joinWaitingRoom(f.third, "full1");
        CHECK(spectated.errorReason.empty());
        CHECK(payloadHasKind(spectated.messages,
                             protocol::RemoteMessageKind::Welcome));
        CHECK(payloadHasKind(spectated.messages,
                             protocol::RemoteMessageKind::State));
        const ClientConn* viewer = f.registry.getClient(f.third);
        REQUIRE(viewer != nullptr);
        CHECK(viewer->state == ClientState::Viewer);
        CHECK(viewer->color == '?');
        CHECK(viewer->matchId == f.registry.getClient(f.host)->matchId);
        for (const auto& message : spectated.messages) {
            const protocol::RemoteMessage parsed =
                protocol::deserializeRemoteMessage(message.payload);
            if (parsed.kind == protocol::RemoteMessageKind::Welcome) {
                CHECK(parsed.welcome.color == '?');
            }
        }
    }

    SUBCASE("room_code_taken against live match code") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "live1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "live1").errorReason.empty());
        CHECK(f.rooms.createWaitingRoom(f.third, "live1").errorReason ==
              "room_code_taken");
    }

    SUBCASE("LEAVE_ROOM from lobby is not_seated") {
        CHECK(f.rooms.cancelWaitingRoom(f.guest).errorReason == "not_seated");
    }

    SUBCASE("LEAVE_ROOM from Seated is not_seated") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "seat1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "seat1").errorReason.empty());
        CHECK(f.rooms.cancelWaitingRoom(f.host).errorReason == "not_seated");
        CHECK(f.registry.getClient(f.host)->state == ClientState::Seated);
    }
}

TEST_CASE("RoomManager cancel clears waiting so join fails") {
    RoomFixture f;
    REQUIRE(f.rooms.createWaitingRoom(f.host, "gone").errorReason.empty());
    CHECK(f.rooms.isWaitingCreator(f.host));
    REQUIRE(f.rooms.cancelWaitingRoom(f.host).errorReason.empty());
    CHECK_FALSE(f.rooms.isWaitingCreator(f.host));
    CHECK(f.rooms.joinWaitingRoom(f.guest, "gone").errorReason == "room_not_found");
}

TEST_CASE("RoomManager whitespace-only CREATE generates code") {
    RoomFixture f;
    const RoomCommandResult created = f.rooms.createWaitingRoom(f.host, "   ");
    CHECK(created.errorReason.empty());
    CHECK(roomWaitingCode(created.messages).size() == 6);
}

TEST_CASE("RoomManager spectator broadcast and disconnect isolation") {
    RoomFixture f;
    REQUIRE(f.rooms.createWaitingRoom(f.host, "watch").errorReason.empty());
    REQUIRE(f.rooms.joinWaitingRoom(f.guest, "watch").errorReason.empty());
    REQUIRE(f.rooms.joinWaitingRoom(f.third, "watch").errorReason.empty());

    const int matchId = f.registry.getClient(f.host)->matchId;
    REQUIRE(matchId >= 0);
    CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);

    SUBCASE("state broadcast includes spectator handle") {
        const RoomCommandResult moved =
            f.rooms.handleSeatedCommand(f.host, "WMe2e4");
        CHECK(moved.errorReason.empty());
        CHECK(messagesContainFor(moved.messages, f.third,
                                 protocol::RemoteMessageKind::State));
    }

    SUBCASE("spectator disconnect does not soft-disconnect the match") {
        f.rooms.removeSpectator(matchId, f.third);
        const SoftDisconnectOutcome soft = f.rooms.markSeatDisconnected(
            matchId, f.third, std::chrono::steady_clock::now());
        CHECK(soft.kind == SoftDisconnectOutcome::Kind::NotFound);

        const SoftDisconnectOutcome whiteSoft = f.rooms.markSeatDisconnected(
            matchId, f.host, std::chrono::steady_clock::now());
        CHECK(whiteSoft.kind == SoftDisconnectOutcome::Kind::SoftMarked);
        CHECK(f.registry.getClient(f.guest)->state == ClientState::Seated);
    }

    SUBCASE("double seat disconnect notifies spectator with match_gone") {
        REQUIRE(f.rooms.markSeatDisconnected(
                      matchId, f.host, std::chrono::steady_clock::now())
                    .kind == SoftDisconnectOutcome::Kind::SoftMarked);
        const SoftDisconnectOutcome both = f.rooms.markSeatDisconnected(
            matchId, f.guest, std::chrono::steady_clock::now());
        CHECK(both.kind == SoftDisconnectOutcome::Kind::DoubleDisconnect);
        CHECK(messagesContainFor(both.messages, f.third,
                                 protocol::RemoteMessageKind::Error));
        for (const auto& message : both.messages) {
            if (sameHdl(message.hdl, f.third)) {
                CHECK(protocol::deserializeRemoteMessage(message.payload).reason ==
                      "match_gone");
            }
        }
        CHECK(f.registry.getClient(f.third)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.third)->matchId == -1);
    }

    SUBCASE("reconnect countdown is seat-only not spectator") {
        const SoftDisconnectOutcome soft = f.rooms.markSeatDisconnected(
            matchId, f.host, std::chrono::steady_clock::now());
        CHECK(soft.kind == SoftDisconnectOutcome::Kind::SoftMarked);
        CHECK(messagesContainFor(soft.messages, f.guest,
                                 protocol::RemoteMessageKind::OpponentDisconnected));
        CHECK_FALSE(messagesContainFor(
            soft.messages, f.third,
            protocol::RemoteMessageKind::OpponentDisconnected));

        const auto tickMsgs = f.rooms.tickAll(16);
        CHECK_FALSE(messagesContainFor(
            tickMsgs, f.third,
            protocol::RemoteMessageKind::OpponentDisconnected));
    }

    SUBCASE("disconnect_timeout broadcasts then match_gone to spectator") {
        f.users.loginOrRegister("alice", "x");
        f.users.loginOrRegister("bob", "x");
        const auto past = std::chrono::steady_clock::now() -
                          std::chrono::milliseconds(
                              MatchRoom::kReconnectTimeoutMs + 1000);
        REQUIRE(f.rooms.markSeatDisconnected(matchId, f.host, past).kind ==
                SoftDisconnectOutcome::Kind::SoftMarked);

        const auto msgs = f.rooms.tickAll(16);
        bool spectatorGotTimeoutState = false;
        bool spectatorGotMatchGone = false;
        for (const auto& message : msgs) {
            if (!sameHdl(message.hdl, f.third)) {
                continue;
            }
            const protocol::RemoteMessage parsed =
                protocol::deserializeRemoteMessage(message.payload);
            if (parsed.kind == protocol::RemoteMessageKind::State &&
                parsed.state.reason == "disconnect_timeout") {
                spectatorGotTimeoutState = true;
            }
            if (parsed.kind == protocol::RemoteMessageKind::Error &&
                parsed.reason == "match_gone") {
                spectatorGotMatchGone = true;
            }
        }
        CHECK(spectatorGotTimeoutState);
        CHECK(spectatorGotMatchGone);
        CHECK(f.registry.getClient(f.third)->state == ClientState::Authenticated);
    }

    SUBCASE("stale spectator hdl skipped in broadcast") {
        f.registry.removeConnection(f.third);
        const RoomCommandResult moved =
            f.rooms.handleSeatedCommand(f.host, "WMe2e4");
        CHECK(moved.errorReason.empty());
        CHECK_FALSE(messagesContainFor(moved.messages, f.third,
                                       protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, f.host,
                                 protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, f.guest,
                                 protocol::RemoteMessageKind::State));
    }
}

TEST_CASE("RoomManager spectator join edge cases") {
    RoomFixture f;
    REQUIRE(f.rooms.createWaitingRoom(f.host, "MiXeD1").errorReason.empty());
    REQUIRE(f.rooms.joinWaitingRoom(f.guest, "mixed1").errorReason.empty());

    SUBCASE("JOIN live code is case-insensitive") {
        const RoomCommandResult spectated =
            f.rooms.joinWaitingRoom(f.third, "mixed1");
        CHECK(spectated.errorReason.empty());
        CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);
        CHECK(f.registry.getClient(f.third)->matchId ==
              f.registry.getClient(f.host)->matchId);
    }

    SUBCASE("multiple spectators both receive state") {
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "MIXED1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.fourth, "mixed1").errorReason.empty());
        CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);
        CHECK(f.registry.getClient(f.fourth)->state == ClientState::Viewer);

        const RoomCommandResult moved =
            f.rooms.handleSeatedCommand(f.host, "WMe2e4");
        CHECK(messagesContainFor(moved.messages, f.third,
                                 protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, f.fourth,
                                 protocol::RemoteMessageKind::State));
    }

    SUBCASE("LEAVE_ROOM while Viewer is not_seated and stays Viewer") {
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "MIXED1").errorReason.empty());
        CHECK(f.rooms.cancelWaitingRoom(f.third).errorReason == "not_seated");
        CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);
    }

    SUBCASE("Viewer cannot JOIN again") {
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "MIXED1").errorReason.empty());
        CHECK(f.rooms.joinWaitingRoom(f.third, "MIXED1").errorReason ==
              "viewer_cannot_play");
    }
}
