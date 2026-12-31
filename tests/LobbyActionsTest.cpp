#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"
#include "protocol/StateSerializer.h"
#include "server/LocalLobbyActions.h"
#include "server/RelayLobbyActions.h"
#include "server/redis/GameAllocator.h"
#include "server/redis/InMemoryMatchmakingQueue.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"
#include "util/Logger.h"

#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace {

class PayloadTransport : public IClientTransport {
public:
    std::vector<std::string> sent;

    bool send(ConnectionHdl /*hdl*/, const std::string& payload) override {
        sent.push_back(payload);
        return true;
    }
};

struct Clients {
    ConnectionRegistry registry;
    PayloadTransport transport;
    ClientNotifier notifier{registry, transport};
    std::shared_ptr<void> alive;
    ConnectionHdl hdl = makeTestHdl(alive);

    Clients() {
        registry.registerConnection(hdl);
        registry.setAuthenticated(hdl, "alice", 1200, 1);
    }

    ClientState state() { return registry.getClient(hdl)->state; }
};

struct RelayFixture : Clients {
    std::vector<AuthInboxEnvelope> published;
    bool reachable = true;
    RelayLobbyActions lobby{registry, notifier, "edge-1",
                            [this](const AuthInboxEnvelope& envelope) {
                                published.push_back(envelope);
                                return reachable;
                            }};
};

struct LocalFixture : Clients {
    FakeUserRepository repo;
    UserService users{repo};
    std::ostringstream out;
    InMemorySessionTicketStore ticketStore;
    SessionTicketService tickets{std::string("test-secret"), ticketStore};
    InMemoryRoutingStore routing;
    GameAllocator allocator{routing};
    RoomManager rooms{registry, users,  tickets,       routing,
                      allocator, out,   "assets/sounds", out};
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator{registry, queue};
    Logger logger{"logs/lobby_actions_test.log"};
    LocalLobbyActions lobby{rooms, coordinator, registry, notifier, logger};
};

}  // namespace

TEST_CASE("RelayLobbyActions forwards who is asking") {
    RelayFixture f;
    f.lobby.joinRoom(f.hdl, "abc");

    REQUIRE(f.published.size() == 1);
    CHECK(f.published[0].type == "join_room");
    CHECK(f.published[0].code == "abc");
    CHECK(f.published[0].userId == 1);
    CHECK(f.published[0].username == "alice");
    CHECK(f.published[0].rating == 1200);
    CHECK(f.published[0].edgeId == "edge-1");
    CHECK(f.transport.sent.empty());
}

TEST_CASE("RelayLobbyActions PLAY is undone when Auth cannot be reached") {
    RelayFixture f;
    f.reachable = false;
    f.lobby.play(f.hdl);

    CHECK(f.state() == ClientState::Authenticated);
    CHECK(f.transport.sent == std::vector<std::string>{
                                  protocol::serializeErrorJson(
                                      "relay_unavailable")});
}

TEST_CASE("RelayLobbyActions resign names the seat's room") {
    RelayFixture f;
    f.registry.setSeated(f.hdl, 7, 'W');

    SUBCASE("bound seat") {
        f.registry.setRoomBound(f.hdl, "9");
        f.lobby.resign(f.hdl);
        REQUIRE(f.published.size() == 1);
        CHECK(f.published[0].roomId == "9");
    }
    SUBCASE("unbound seat") {
        f.lobby.resign(f.hdl);
        REQUIRE(f.published.size() == 1);
        CHECK(f.published[0].roomId == "7");
    }
}

TEST_CASE("Lobby actions ignore an unknown connection") {
    std::shared_ptr<void> alive;
    const ConnectionHdl stranger = makeTestHdl(alive);

    SUBCASE("relay") {
        RelayFixture f;
        f.lobby.play(stranger);
        f.lobby.createRoom(stranger, "abc");
        f.lobby.resign(stranger);
        CHECK(f.published.empty());
        CHECK(f.transport.sent.empty());
    }
    SUBCASE("local play") {
        LocalFixture f;
        f.lobby.play(stranger);
        CHECK(f.transport.sent.empty());
    }
}

TEST_CASE("LocalLobbyActions answers from this process") {
    LocalFixture f;

    SUBCASE("create then leave") {
        f.lobby.createRoom(f.hdl, "abc");
        CHECK(f.state() == ClientState::WaitingInRoom);
        f.lobby.leaveRoom(f.hdl);
        CHECK(f.state() == ClientState::Authenticated);
        CHECK(f.transport.sent == std::vector<std::string>{
                                      protocol::serializeRoomWaitingJson("ABC"),
                                      protocol::serializeRoomLeftJson()});
    }
    SUBCASE("errors go back to the caller") {
        f.lobby.joinRoom(f.hdl, "nope1");
        f.lobby.resign(f.hdl);
        CHECK(f.transport.sent ==
              std::vector<std::string>{
                  protocol::serializeErrorJson("room_not_found"),
                  protocol::serializeErrorJson("not_seated")});
    }
    SUBCASE("play queues the player") {
        f.lobby.play(f.hdl);
        CHECK(f.state() == ClientState::Queued);
        CHECK(f.transport.sent ==
              std::vector<std::string>{protocol::serializeSearchingJson()});
    }
}

TEST_CASE("RelayLobbyActions asks Auth to stop watching") {
    RelayFixture f;
    f.registry.setViewer(f.hdl, "alice", 1200, -1);
    f.lobby.stopWatching(f.hdl);

    REQUIRE(f.published.size() == 1);
    CHECK(f.published[0].type == "leave_room");
    CHECK(f.published[0].userId == 1);
    // Only the answer from Auth changes the state.
    CHECK(f.state() == ClientState::Viewer);
    CHECK(f.transport.sent.empty());
}

TEST_CASE("LocalLobbyActions refuses to stop watching for a non viewer") {
    LocalFixture f;
    f.lobby.stopWatching(f.hdl);
    CHECK(f.transport.sent == std::vector<std::string>{
                                  protocol::serializeErrorJson("not_seated")});
}
