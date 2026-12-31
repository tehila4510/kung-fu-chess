#include "doctest.h"
#include "server/RoomManager.h"

#include "FakeUserRepository.h"
#include "auth/UserService.h"
#include "protocol/StateDeserializer.h"
#include "protocol/StateSerializer.h"
#include "server/redis/GameAllocator.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"
#include "server/redis/SessionTicketService.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

ConnectionHdl makeHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}

void auth(ConnectionRegistry& registry, ConnectionHdl hdl, const std::string& user,
          int rating, std::int64_t userId) {
    registry.registerConnection(hdl);
    registry.setAuthenticated(hdl, user, rating, userId);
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

bool messagesContainFor(const std::vector<OutboundMessage>& messages,
                        std::int64_t userId, protocol::RemoteMessageKind kind) {
    for (const auto& message : messages) {
        if (message.userId != userId) {
            continue;
        }
        if (protocol::deserializeRemoteMessage(message.payload).kind == kind) {
            return true;
        }
    }
    return false;
}

struct RoomFixture {
    FakeUserRepository repo;
    UserService users{repo};
    ConnectionRegistry registry;
    std::ostringstream moveLog;
    std::ostringstream soundOut;
    InMemorySessionTicketStore ticketStore_;
    SessionTicketService tickets_;
    InMemoryRoutingStore routing_;
    GameAllocator allocator_;
    RoomManager rooms;

    std::shared_ptr<void> aliveA;
    std::shared_ptr<void> aliveB;
    std::shared_ptr<void> aliveC;
    std::shared_ptr<void> aliveD;
    std::shared_ptr<void> aliveE;
    ConnectionHdl host = makeHdl(aliveA);
    ConnectionHdl guest = makeHdl(aliveB);
    ConnectionHdl third = makeHdl(aliveC);
    ConnectionHdl fourth = makeHdl(aliveD);
    ConnectionHdl fifth = makeHdl(aliveE);

    RoomFixture()
        : tickets_(std::string("test-session-ticket-secret"), ticketStore_),
          allocator_(routing_),
          rooms(registry, users, tickets_, routing_, allocator_, moveLog,
                "assets/sounds", soundOut) {
        routing_.registerContainer("test-container");
        auth(registry, host, "alice", 1500, 1);
        auth(registry, guest, "bob", 1510, 2);
        auth(registry, third, "carol", 1520, 3);
        auth(registry, fourth, "dave", 1530, 4);
        auth(registry, fifth, "erin", 1540, 5);
    }
};

}  // namespace

// Friend of RoomManager — must be global (matches friend declaration).
struct RoomManagerTestPeer {
    static void forceGameOver(RoomManager& rm, int matchId, char winner) {
        rm.rooms_.at(matchId)->session().endGame(winner, "king_captured");
    }
};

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

TEST_CASE("RoomManager PLAY createMatch writes room authoritative route") {
    RoomFixture f;
    const auto msgs = f.rooms.createMatch(f.host, f.guest, true);
    REQUIRE_FALSE(msgs.empty());
    const auto auth = f.routing_.getRoomAuthoritative("1");
    REQUIRE(auth.has_value());
    CHECK(*auth == "test-container");
}

TEST_CASE("RoomManager private createMatch does not write room route") {
    RoomFixture f;
    const auto msgs = f.rooms.createMatch(f.host, f.guest, false);
    REQUIRE_FALSE(msgs.empty());
    CHECK_FALSE(f.routing_.getRoomAuthoritative("1").has_value());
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

    SUBCASE("generated empty codes are unique across concurrent waiting rooms") {
        std::set<std::string> codes;
        for (ConnectionHdl hdl :
             {f.host, f.guest, f.third, f.fourth}) {
            const RoomCommandResult created = f.rooms.createWaitingRoom(hdl, "");
            REQUIRE(created.errorReason.empty());
            const std::string code = roomWaitingCode(created.messages);
            CHECK(code.size() == 6);
            CHECK(codes.insert(code).second);
        }
        CHECK(codes.size() == 4);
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
                CHECK(parsed.welcome.whiteUsername == "alice");
                CHECK(parsed.welcome.blackUsername == "bob");
                CHECK(parsed.welcome.whiteRating == 1500);
                CHECK(parsed.welcome.blackRating == 1510);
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
        CHECK(messagesContainFor(moved.messages, 3,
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
        CHECK(messagesContainFor(both.messages, 3,
                                 protocol::RemoteMessageKind::Error));
        for (const auto& message : both.messages) {
            if (message.userId == 3) {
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
        CHECK(messagesContainFor(soft.messages, 2,
                                 protocol::RemoteMessageKind::OpponentDisconnected));
        CHECK_FALSE(messagesContainFor(
            soft.messages, 3,
            protocol::RemoteMessageKind::OpponentDisconnected));

        const auto tickMsgs = f.rooms.tickAll(std::chrono::steady_clock::now());
        CHECK_FALSE(messagesContainFor(
            tickMsgs, 3,
            protocol::RemoteMessageKind::OpponentDisconnected));
    }

    SUBCASE("disconnect_timeout broadcasts then match_gone to spectator") {
        f.users.loginOrRegister("alice", "x");
        f.users.loginOrRegister("bob", "x");
        const auto past = std::chrono::steady_clock::now() -
                          std::chrono::milliseconds(
                              MatchRoom::reconnectTimeoutMs() + 1000);
        REQUIRE(f.rooms.markSeatDisconnected(matchId, f.host, past).kind ==
                SoftDisconnectOutcome::Kind::SoftMarked);

        const auto msgs = f.rooms.tickAll(std::chrono::steady_clock::now());
        bool spectatorGotTimeoutState = false;
        bool spectatorGotMatchGone = false;
        for (const auto& message : msgs) {
            if (message.userId != 3) {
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

    SUBCASE("a spectator who left is not in the broadcast") {
        // The order onClose uses.
        f.rooms.removeSpectator(matchId, f.third);
        f.registry.removeConnection(f.third);
        const RoomCommandResult moved =
            f.rooms.handleSeatedCommand(f.host, "WMe2e4");
        CHECK(moved.errorReason.empty());
        CHECK_FALSE(messagesContainFor(moved.messages, 3,
                                       protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, 1,
                                 protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, 2,
                                 protocol::RemoteMessageKind::State));
    }

    // On a split deployment the connection lives on an Edge, not here.
    SUBCASE("a spectator without a local connection still gets the broadcast") {
        f.registry.removeConnection(f.third);
        const RoomCommandResult moved =
            f.rooms.handleSeatedCommand(f.host, "WMe2e4");
        CHECK(moved.errorReason.empty());
        CHECK(messagesContainFor(moved.messages, 3,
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
        CHECK(messagesContainFor(moved.messages, 3,
                                 protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, 4,
                                 protocol::RemoteMessageKind::State));
    }

    SUBCASE("leaveSpectator removes Viewer, returns Authenticated, match continues") {
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "MIXED1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.fourth, "MIXED1").errorReason.empty());
        CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);
        CHECK(f.registry.getClient(f.fourth)->state == ClientState::Viewer);

        const RoomCommandResult left = f.rooms.leaveSpectator(f.third);
        CHECK(left.errorReason.empty());
        CHECK(messagesContainFor(left.messages, 3,
                                 protocol::RemoteMessageKind::RoomLeft));
        CHECK(f.registry.getClient(f.third)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.third)->matchId == -1);

        CHECK(f.registry.getClient(f.host)->state == ClientState::Seated);
        CHECK(f.registry.getClient(f.guest)->state == ClientState::Seated);
        CHECK(f.registry.getClient(f.fourth)->state == ClientState::Viewer);

        const RoomCommandResult moved =
            f.rooms.handleSeatedCommand(f.host, "WMe2e4");
        CHECK(moved.errorReason.empty());
        CHECK_FALSE(messagesContainFor(moved.messages, 3,
                                       protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, 4,
                                 protocol::RemoteMessageKind::State));
    }

    SUBCASE("cancelWaitingRoom while Viewer is still not_seated") {
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "MIXED1").errorReason.empty());
        CHECK(f.rooms.cancelWaitingRoom(f.third).errorReason == "not_seated");
        CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);
    }

    SUBCASE("Viewer cannot JOIN again") {
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "MIXED1").errorReason.empty());
        CHECK(f.rooms.joinWaitingRoom(f.third, "MIXED1").errorReason ==
              "viewer_cannot_play");
    }

    SUBCASE("Viewer of room A cannot JOIN room B") {
        REQUIRE(f.rooms.createWaitingRoom(f.third, "roomB").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.fourth, "MIXED1").errorReason.empty());
        CHECK(f.registry.getClient(f.fourth)->state == ClientState::Viewer);
        CHECK(f.rooms.joinWaitingRoom(f.fourth, "ROOMB").errorReason ==
              "viewer_cannot_play");
        CHECK(f.registry.getClient(f.fourth)->state == ClientState::Viewer);
        CHECK(f.registry.getClient(f.fourth)->matchId ==
              f.registry.getClient(f.host)->matchId);
    }
}

TEST_CASE("RoomManager edge cases — teardown, spectator moves, rebind, ELO") {
    RoomFixture f;

    SUBCASE("waiting creator disconnect path frees code immediately") {
        // WebSocketServer::onClose calls cancelWaitingRoom for WaitingInRoom.
        REQUIRE(f.rooms.createWaitingRoom(f.host, "sock1").errorReason.empty());
        REQUIRE(f.rooms.cancelWaitingRoom(f.host).errorReason.empty());
        CHECK(f.registry.getClient(f.host)->state == ClientState::Authenticated);
        CHECK(f.rooms.joinWaitingRoom(f.guest, "sock1").errorReason ==
              "room_not_found");
        CHECK(f.rooms.createWaitingRoom(f.guest, "sock1").errorReason.empty());
    }

    SUBCASE("serialized CREATE race: exactly one wins identical code") {
        // Server handlers are serialized; model the race as back-to-back creates.
        std::atomic<int> wins{0};
        std::atomic<int> taken{0};
        std::mutex roomsMutex;
        auto tryCreate = [&](ConnectionHdl hdl) {
            std::lock_guard<std::mutex> lock(roomsMutex);
            const RoomCommandResult created =
                f.rooms.createWaitingRoom(hdl, "race1");
            if (created.errorReason.empty()) {
                wins.fetch_add(1);
            } else if (created.errorReason == "room_code_taken") {
                taken.fetch_add(1);
            }
        };
        std::thread t1(tryCreate, f.host);
        std::thread t2(tryCreate, f.guest);
        t1.join();
        t2.join();
        CHECK(wins.load() == 1);
        CHECK(taken.load() == 1);
        const bool hostWaiting =
            f.registry.getClient(f.host)->state == ClientState::WaitingInRoom;
        const bool guestWaiting =
            f.registry.getClient(f.guest)->state == ClientState::WaitingInRoom;
        CHECK(hostWaiting != guestWaiting);
    }

    SUBCASE("code reusable after live match tear-down") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "again").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "again").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;
        REQUIRE(matchId >= 0);
        f.rooms.tearDownMatch(matchId, ConnectionHdl{});
        CHECK(f.rooms.joinWaitingRoom(f.third, "again").errorReason ==
              "room_not_found");
        const RoomCommandResult reused = f.rooms.createWaitingRoom(f.third, "again");
        CHECK(reused.errorReason.empty());
        CHECK(roomWaitingCode(reused.messages) == "AGAIN");
    }

    SUBCASE("spectator join gets non-empty current board state") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "liveS").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "liveS").errorReason.empty());
        REQUIRE(f.rooms.handleSeatedCommand(f.host, "WMe2e4").errorReason.empty());

        const RoomCommandResult spectated =
            f.rooms.joinWaitingRoom(f.third, "liveS");
        REQUIRE(spectated.errorReason.empty());
        bool sawState = false;
        for (const auto& message : spectated.messages) {
            const protocol::RemoteMessage parsed =
                protocol::deserializeRemoteMessage(message.payload);
            if (parsed.kind != protocol::RemoteMessageKind::State) {
                continue;
            }
            sawState = true;
            CHECK_FALSE(parsed.state.snapshot.cells.empty());
        }
        CHECK(sawState);
        CHECK(f.registry.getClient(f.third)->color == '?');
    }

    SUBCASE("spectator seated-command is rejected and does not move") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "ro1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "ro1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "ro1").errorReason.empty());
        // Wire layer maps Viewer moves to viewer_readonly; RoomManager rejects
        // non-Seated handles as not_seated before any engine call.
        const RoomCommandResult rejected =
            f.rooms.handleSeatedCommand(f.third, "WMd7d5");
        CHECK(rejected.errorReason == "not_seated");
        CHECK(rejected.messages.empty());
        CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);
    }

    SUBCASE("three spectators all receive the same move broadcast") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "crowd").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "crowd").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "crowd").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.fourth, "crowd").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.fifth, "crowd").errorReason.empty());

        const RoomCommandResult moved =
            f.rooms.handleSeatedCommand(f.host, "WMe2e4");
        CHECK(moved.errorReason.empty());
        CHECK(messagesContainFor(moved.messages, 3,
                                 protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, 4,
                                 protocol::RemoteMessageKind::State));
        CHECK(messagesContainFor(moved.messages, 5,
                                 protocol::RemoteMessageKind::State));
    }

    SUBCASE("match end while spectating returns Viewer to Authenticated") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "end1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "end1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "end1").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;

        // Force game-over then seat disconnect → AlreadyOver tear-down.
        // Find MatchRoom via markSeatDisconnected after endGame through soft path:
        // endGame via timeout path with registered users.
        f.users.loginOrRegister("alice", "x");
        f.users.loginOrRegister("bob", "x");
        const auto past = std::chrono::steady_clock::now() -
                          std::chrono::milliseconds(
                              MatchRoom::reconnectTimeoutMs() + 1000);
        REQUIRE(f.rooms.markSeatDisconnected(matchId, f.host, past).kind ==
                SoftDisconnectOutcome::Kind::SoftMarked);
        const auto msgs = f.rooms.tickAll(std::chrono::steady_clock::now());
        CHECK(messagesContainFor(msgs, 3,
                                 protocol::RemoteMessageKind::Error));
        CHECK(f.registry.getClient(f.third)->state == ClientState::Authenticated);
        CHECK(f.rooms.createWaitingRoom(f.third, "fresh").errorReason.empty());
    }

    SUBCASE("JOIN after both seats torn down is room_not_found") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "dead1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "dead1").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;
        REQUIRE(f.rooms.markSeatDisconnected(
                      matchId, f.host, std::chrono::steady_clock::now())
                    .kind == SoftDisconnectOutcome::Kind::SoftMarked);
        REQUIRE(f.rooms.markSeatDisconnected(
                      matchId, f.guest, std::chrono::steady_clock::now())
                    .kind == SoftDisconnectOutcome::Kind::DoubleDisconnect);
        CHECK(f.rooms.joinWaitingRoom(f.third, "dead1").errorReason ==
              "room_not_found");
    }

    SUBCASE("soft-disconnect rebind resumes and lifts freeze") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "reb1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "reb1").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;
        const auto now = std::chrono::steady_clock::now();
        REQUIRE(f.rooms.markSeatDisconnected(matchId, f.host, now).kind ==
                SoftDisconnectOutcome::Kind::SoftMarked);
        CHECK(f.rooms.handleSeatedCommand(f.guest, "BMd7d5").errorReason ==
              "awaiting_reconnect");

        // Mirror onClose: drop the dead socket before AUTH rebind.
        f.registry.removeConnection(f.host);
        std::shared_ptr<void> aliveNew;
        ConnectionHdl host2 = makeHdl(aliveNew);
        f.registry.registerConnection(host2);
        const RebindOutcome rebound = f.rooms.tryRebind("alice", host2, 1500, 1);
        CHECK(rebound.ok);
        CHECK(rebound.color == 'W');
        CHECK(messagesContainFor(rebound.messages, 2,
                                 protocol::RemoteMessageKind::OpponentReconnected));
        CHECK(f.rooms.handleSeatedCommand(f.guest, "BMd7d5").errorReason.empty());
    }

    SUBCASE("disconnect_timeout updates ELO for both players") {
        f.users.loginOrRegister("alice", "pw");
        f.users.loginOrRegister("bob", "pw");
        const int aliceBefore = f.users.loginOrRegister("alice", "pw").rating;
        const int bobBefore = f.users.loginOrRegister("bob", "pw").rating;

        REQUIRE(f.rooms.createWaitingRoom(f.host, "elo1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "elo1").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;
        const auto past = std::chrono::steady_clock::now() -
                          std::chrono::milliseconds(
                              MatchRoom::reconnectTimeoutMs() + 1000);
        REQUIRE(f.rooms.markSeatDisconnected(matchId, f.host, past).kind ==
                SoftDisconnectOutcome::Kind::SoftMarked);
        f.rooms.tickAll(std::chrono::steady_clock::now());

        const int aliceAfter = f.users.loginOrRegister("alice", "pw").rating;
        const int bobAfter = f.users.loginOrRegister("bob", "pw").rating;
        // Black (bob) wins on white disconnect timeout.
        CHECK(bobAfter > bobBefore);
        CHECK(aliceAfter < aliceBefore);
    }

    SUBCASE("double-disconnect tears down without ELO change") {
        f.users.loginOrRegister("alice", "pw");
        f.users.loginOrRegister("bob", "pw");
        const int aliceBefore = f.users.loginOrRegister("alice", "pw").rating;
        const int bobBefore = f.users.loginOrRegister("bob", "pw").rating;

        REQUIRE(f.rooms.createWaitingRoom(f.host, "elo0").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "elo0").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;
        const auto now = std::chrono::steady_clock::now();
        REQUIRE(f.rooms.markSeatDisconnected(matchId, f.host, now).kind ==
                SoftDisconnectOutcome::Kind::SoftMarked);
        REQUIRE(f.rooms.markSeatDisconnected(matchId, f.guest, now).kind ==
                SoftDisconnectOutcome::Kind::DoubleDisconnect);

        CHECK(f.users.loginOrRegister("alice", "pw").rating == aliceBefore);
        CHECK(f.users.loginOrRegister("bob", "pw").rating == bobBefore);
    }
}

TEST_CASE("RoomManager normal game over tears down room") {
    RoomFixture f;
    f.users.loginOrRegister("alice", "pw");
    f.users.loginOrRegister("bob", "pw");

    SUBCASE("handleSeatedCommand STATE tears down and frees live code") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "END1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "END1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "END1").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;
        REQUIRE(matchId >= 0);
        CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);

        RoomManagerTestPeer::forceGameOver(f.rooms, matchId, 'W');
        const RoomCommandResult result =
            f.rooms.handleSeatedCommand(f.host, "STATE");
        CHECK(result.errorReason.empty());

        CHECK(f.registry.getClient(f.host)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.host)->matchId == -1);
        CHECK(f.registry.getClient(f.guest)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.guest)->matchId == -1);
        CHECK(f.registry.getClient(f.third)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.third)->matchId == -1);
        CHECK(messagesContainFor(result.messages, 3,
                                 protocol::RemoteMessageKind::Error));
        for (const auto& message : result.messages) {
            if (message.userId == 3) {
                const protocol::RemoteMessage parsed =
                    protocol::deserializeRemoteMessage(message.payload);
                if (parsed.kind == protocol::RemoteMessageKind::Error) {
                    CHECK(parsed.reason == "match_gone");
                }
            }
        }

        // Live code freed — another player can create with the same code.
        CHECK(f.rooms.createWaitingRoom(f.fourth, "END1").errorReason.empty());
        CHECK(f.registry.getClient(f.fourth)->state == ClientState::WaitingInRoom);
    }

    SUBCASE("tickAll tears down after forceGameOver") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "END2").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "END2").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;
        REQUIRE(matchId >= 0);

        RoomManagerTestPeer::forceGameOver(f.rooms, matchId, 'B');
        const auto msgs = f.rooms.tickAll(std::chrono::steady_clock::now());
        (void)msgs;

        CHECK(f.registry.getClient(f.host)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.host)->matchId == -1);
        CHECK(f.registry.getClient(f.guest)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.guest)->matchId == -1);

        // Seats cleared — players can start a new room / PLAY path.
        CHECK(f.rooms.createWaitingRoom(f.host, "END2").errorReason.empty());
        CHECK(f.registry.getClient(f.host)->state == ClientState::WaitingInRoom);
    }

    SUBCASE("wire WAIT is rejected with wait_not_allowed state") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "WAIT1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "WAIT1").errorReason.empty());
        const RoomCommandResult result =
            f.rooms.handleSeatedCommand(f.host, "WAIT 100");
        CHECK(result.errorReason.empty());
        bool sawRejected = false;
        for (const auto& message : result.messages) {
            const protocol::RemoteMessage parsed =
                protocol::deserializeRemoteMessage(message.payload);
            if (parsed.kind == protocol::RemoteMessageKind::State) {
                CHECK(parsed.state.status == "rejected");
                CHECK(parsed.state.reason == "wait_not_allowed");
                sawRejected = true;
            }
        }
        CHECK(sawRejected);
        // Match still live after rejected WAIT.
        CHECK(f.registry.getClient(f.host)->state == ClientState::Seated);
    }
}

TEST_CASE("RoomManager seated resign tears down match") {
    RoomFixture f;
    f.users.loginOrRegister("alice", "pw");
    f.users.loginOrRegister("bob", "pw");

    SUBCASE("resignSeat broadcasts reasons, updates ELO, frees code") {
        const int aliceBefore = f.users.loginOrRegister("alice", "pw").rating;
        const int bobBefore = f.users.loginOrRegister("bob", "pw").rating;

        REQUIRE(f.rooms.createWaitingRoom(f.host, "RES1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "RES1").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.third, "RES1").errorReason.empty());
        CHECK(f.registry.getClient(f.third)->state == ClientState::Viewer);

        const RoomCommandResult result = f.rooms.resignSeat(f.host);
        CHECK(result.errorReason.empty());

        bool sawYouResigned = false;
        bool sawOpponentResigned = false;
        bool sawPlayerResigned = false;
        bool sawMatchGone = false;
        bool sawOpponentDisconnected = false;
        for (const auto& message : result.messages) {
            const protocol::RemoteMessage parsed =
                protocol::deserializeRemoteMessage(message.payload);
            if (parsed.kind == protocol::RemoteMessageKind::OpponentDisconnected) {
                sawOpponentDisconnected = true;
            }
            if (message.userId == 1 &&
                parsed.kind == protocol::RemoteMessageKind::State) {
                CHECK(parsed.state.reason == "you_resigned");
                CHECK(parsed.state.gameOver);
                sawYouResigned = true;
            }
            if (message.userId == 2 &&
                parsed.kind == protocol::RemoteMessageKind::State) {
                CHECK(parsed.state.reason == "opponent_resigned");
                CHECK(parsed.state.gameOver);
                sawOpponentResigned = true;
            }
            if (message.userId == 3) {
                if (parsed.kind == protocol::RemoteMessageKind::State &&
                    parsed.state.reason == "player_resigned") {
                    sawPlayerResigned = true;
                }
                if (parsed.kind == protocol::RemoteMessageKind::Error &&
                    parsed.reason == "match_gone") {
                    sawMatchGone = true;
                }
            }
        }
        CHECK(sawYouResigned);
        CHECK(sawOpponentResigned);
        CHECK(sawPlayerResigned);
        CHECK(sawMatchGone);
        CHECK_FALSE(sawOpponentDisconnected);

        CHECK(f.registry.getClient(f.host)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.host)->matchId == -1);
        CHECK(f.registry.getClient(f.guest)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.guest)->matchId == -1);
        CHECK(f.registry.getClient(f.third)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.third)->matchId == -1);

        // White resigned → Black (bob) wins.
        const int aliceAfter = f.users.loginOrRegister("alice", "pw").rating;
        const int bobAfter = f.users.loginOrRegister("bob", "pw").rating;
        CHECK(bobAfter > bobBefore);
        CHECK(aliceAfter < aliceBefore);

        bool sawRatings = false;
        for (const auto& message : result.messages) {
            if (message.userId != 1) {
                continue;
            }
            const protocol::RemoteMessage parsed =
                protocol::deserializeRemoteMessage(message.payload);
            if (parsed.kind == protocol::RemoteMessageKind::State &&
                parsed.state.hasRatings) {
                CHECK(parsed.state.whiteRating == aliceAfter);
                CHECK(parsed.state.blackRating == bobAfter);
                sawRatings = true;
            }
        }
        CHECK(sawRatings);

        CHECK(f.rooms.createWaitingRoom(f.fourth, "RES1").errorReason.empty());
        CHECK(f.registry.getClient(f.fourth)->state == ClientState::WaitingInRoom);
    }

    SUBCASE("resign while opponent soft-disconnected clears reconnect window") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "RES2").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "RES2").errorReason.empty());
        const int matchId = f.registry.getClient(f.host)->matchId;
        REQUIRE(f.rooms.markSeatDisconnected(
                      matchId, f.host, std::chrono::steady_clock::now())
                    .kind == SoftDisconnectOutcome::Kind::SoftMarked);

        const RoomCommandResult result = f.rooms.resignSeat(f.guest);
        CHECK(result.errorReason.empty());
        bool sawYou = false;
        for (const auto& message : result.messages) {
            if (message.userId != 2) {
                continue;
            }
            const protocol::RemoteMessage parsed =
                protocol::deserializeRemoteMessage(message.payload);
            if (parsed.kind == protocol::RemoteMessageKind::State &&
                parsed.state.reason == "you_resigned") {
                sawYou = true;
            }
        }
        CHECK(sawYou);
        CHECK(f.registry.getClient(f.guest)->state == ClientState::Authenticated);
        CHECK(f.registry.getClient(f.guest)->matchId == -1);
        // Second resign after teardown fails cleanly.
        CHECK(f.rooms.resignSeat(f.guest).errorReason == "not_seated");
    }

    SUBCASE("second resignSeat after teardown returns match_gone or not_seated") {
        REQUIRE(f.rooms.createWaitingRoom(f.host, "RES3").errorReason.empty());
        REQUIRE(f.rooms.joinWaitingRoom(f.guest, "RES3").errorReason.empty());
        REQUIRE(f.rooms.resignSeat(f.host).errorReason.empty());
        const std::string second = f.rooms.resignSeat(f.guest).errorReason;
        CHECK((second == "match_gone" || second == "not_seated"));
    }

    SUBCASE("resignSeat from lobby is not_seated") {
        CHECK(f.rooms.resignSeat(f.host).errorReason == "not_seated");
    }
}
