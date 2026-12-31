#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"
#include "protocol/StateSerializer.h"
#include "server/ClientMessageRouter.h"
#include "server/redis/GameAllocator.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"

#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

using Calls = std::vector<std::string>;

class PayloadTransport : public IClientTransport {
public:
    std::vector<std::string> sent;

    bool send(ConnectionHdl /*hdl*/, const std::string& payload) override {
        sent.push_back(payload);
        return true;
    }
};

class RecordingLobby : public ILobbyActions {
public:
    Calls calls;

    void play(ConnectionHdl) override { calls.push_back("play"); }
    void createRoom(ConnectionHdl, const std::string& code) override {
        calls.push_back("create:" + code);
    }
    void joinRoom(ConnectionHdl, const std::string& code) override {
        calls.push_back("join:" + code);
    }
    void leaveRoom(ConnectionHdl) override { calls.push_back("leave"); }
    void resign(ConnectionHdl) override { calls.push_back("resign"); }
};

class RecordingRelay : public IRoomCommandRelay {
public:
    std::vector<SeatCommandRequest> requests;
    RoomCommandResult result;

    RoomCommandResult sendSeatCommand(
        const SeatCommandRequest& request) override {
        requests.push_back(request);
        return result;
    }
};

struct RouterFixture {
    ConnectionRegistry registry;
    PayloadTransport transport;
    ClientNotifier notifier{registry, transport};
    FakeUserRepository repo;
    UserService users{repo};
    std::ostringstream out;
    InMemorySessionTicketStore ticketStore;
    SessionTicketService tickets{std::string("test-secret"), ticketStore};
    InMemoryRoutingStore routing;
    GameAllocator allocator{routing};
    RoomManager rooms{registry, users,  tickets,       routing,
                      allocator, out,   "assets/sounds", out};
    RecordingLobby lobby;
    RecordingRelay relay;
    Calls authLines;
    ClientMessageRouter router{
        registry,  notifier, rooms, tickets, lobby, relay,
        [this](ConnectionHdl, const std::string& line) {
            authLines.push_back(line);
        }};
    std::shared_ptr<void> alive;
    ConnectionHdl hdl = makeTestHdl(alive);

    RouterFixture() { registry.registerConnection(hdl); }

    void login() { registry.setAuthenticated(hdl, "alice", 1200, 1); }

    std::vector<std::string> error(const std::string& reason) {
        return {protocol::serializeErrorJson(reason)};
    }
};

}  // namespace

TEST_CASE("ClientMessageRouter leaves an unauthenticated line to AUTH") {
    RouterFixture f;
    f.router.route(f.hdl, "PLAY");
    CHECK(f.authLines == Calls{"PLAY"});
    CHECK(f.lobby.calls.empty());
}

TEST_CASE("ClientMessageRouter ignores an unknown connection") {
    RouterFixture f;
    std::shared_ptr<void> alive;
    f.router.route(makeTestHdl(alive), "PLAY");
    CHECK(f.authLines.empty());
    CHECK(f.transport.sent.empty());
}

TEST_CASE("ClientMessageRouter turns lobby lines into actions") {
    RouterFixture f;
    f.login();
    for (const std::string line : {"PLAY", "CREATE_ROOM abc", "JOIN_ROOM def",
                                   "LEAVE_ROOM"}) {
        f.router.route(f.hdl, line);
    }
    CHECK(f.lobby.calls == Calls{"play", "create:abc", "join:def", "leave"});
    CHECK(f.transport.sent.empty());

    f.router.route(f.hdl, "JOIN_ROOM");
    CHECK(f.transport.sent == f.error("invalid_room_code"));
    CHECK(f.lobby.calls.size() == 4);
}

TEST_CASE("ClientMessageRouter sends a seated player's lines to the game") {
    RouterFixture f;
    f.login();
    f.registry.setSeated(f.hdl, 7, 'W');

    SUBCASE("a move carries the user and the room") {
        f.router.route(f.hdl, "WMe2e4");
        REQUIRE(f.relay.requests.size() == 1);
        CHECK(f.relay.requests[0].userId == 1);
        CHECK(f.relay.requests[0].roomId == "7");
        CHECK(f.relay.requests[0].wire == "WMe2e4");
    }
    SUBCASE("a relay error reaches the player") {
        f.relay.result.errorReason = "relay_unavailable";
        f.router.route(f.hdl, "WMe2e4");
        CHECK(f.transport.sent == f.error("relay_unavailable"));
    }
    SUBCASE("LEAVE_ROOM resigns") {
        f.router.route(f.hdl, "LEAVE_ROOM");
        CHECK(f.lobby.calls == Calls{"resign"});
        CHECK(f.relay.requests.empty());
    }
    SUBCASE("BIND_ROOM stays in this process") {
        f.router.route(f.hdl, "BIND_ROOM 8 ticket");
        CHECK(f.transport.sent == f.error("ticket_mismatch"));
        CHECK(f.relay.requests.empty());
    }
}

TEST_CASE("ClientMessageRouter keeps a viewer read only") {
    RouterFixture f;
    f.login();
    f.registry.setViewer(f.hdl, "alice", 1200, 7);

    f.router.route(f.hdl, "WMe2e4");
    CHECK(f.transport.sent == f.error("viewer_readonly"));
    CHECK(f.relay.requests.empty());
    CHECK(f.lobby.calls.empty());
}
