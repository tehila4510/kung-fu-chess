#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"

#include <memory>
#include <string>

TEST_CASE("WebSocketServer onMessage safety net survives injected throw") {
    WebSocketServer server(std::make_unique<FakeUserRepository>());
    ConnectionRegistry& registry = WebSocketServerTestPeer::registry(server);

    std::shared_ptr<void> aliveA;
    std::shared_ptr<void> aliveB;
    ConnectionHdl a = makeTestHdl(aliveA);
    ConnectionHdl b = makeTestHdl(aliveB);

    registry.registerConnection(a);
    registry.setAuthenticated(a, "alice", 1200, 1);
    registry.registerConnection(b);
    registry.setAuthenticated(b, "bob", 1200, 2);

    CHECK_NOTHROW(
        WebSocketServerTestPeer::invokeOnMessage(server, a, "__TEST_THROW__"));

    CHECK(registry.getClient(a) != nullptr);
    CHECK(registry.size() == 2);

    CHECK_NOTHROW(WebSocketServerTestPeer::invokeOnMessage(
        server, b, "CREATE_ROOM safe1"));
    const ClientConn* bob = registry.getClient(b);
    REQUIRE(bob != nullptr);
    CHECK(bob->state == ClientState::WaitingInRoom);
    CHECK(bob->roomCode == "SAFE1");
}

TEST_CASE("WebSocketServer onClose safety net survives injected throw") {
    WebSocketServer server(std::make_unique<FakeUserRepository>());
    ConnectionRegistry& registry = WebSocketServerTestPeer::registry(server);

    std::shared_ptr<void> aliveThrow;
    std::shared_ptr<void> aliveKeep;
    ConnectionHdl thrower = makeTestHdl(aliveThrow);
    ConnectionHdl keeper = makeTestHdl(aliveKeep);

    registry.registerConnection(thrower);
    registry.setAuthenticated(thrower, "__TEST_THROW_ON_CLOSE__", 1000, 3);
    registry.registerConnection(keeper);
    registry.setAuthenticated(keeper, "keeper", 1000, 4);

    const std::size_t before = registry.size();
    CHECK(before == 2);

    CHECK_NOTHROW(WebSocketServerTestPeer::invokeOnClose(server, thrower));

    CHECK(registry.getClient(thrower) == nullptr);
    CHECK(registry.getClient(keeper) != nullptr);
    CHECK(registry.size() == 1);
}
