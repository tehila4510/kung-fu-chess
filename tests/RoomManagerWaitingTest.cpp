#include "doctest.h"
#include "server/RoomManager.h"

#include "auth/UserRepository.h"
#include "auth/UserService.h"
#include "protocol/StateDeserializer.h"
#include "protocol/StateSerializer.h"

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
    ConnectionHdl host = makeHdl(aliveA);
    ConnectionHdl guest = makeHdl(aliveB);
    ConnectionHdl third = makeHdl(aliveC);

    RoomFixture() {
        auth(registry, host, "alice", 1500);
        auth(registry, guest, "bob", 1510);
        auth(registry, third, "carol", 1520);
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

    SUBCASE("room_full when joining an already-live coded match") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "full1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "full1").errorReason.empty());
        CHECK(f.rooms.joinWaitingRoom(f.third, "full1").errorReason == "room_full");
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
