#include "doctest.h"
#include "FakeUserRepository.h"
#include "server/WebSocketServer.h"

#include <memory>
#include <string>
#include <websocketpp/frame.hpp>
#include <websocketpp/message_buffer/alloc.hpp>

namespace {

ConnectionHdl makeHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}

using MessageType = websocketpp::config::asio::message_type;
using MsgManager = websocketpp::config::asio::con_msg_manager_type;

WsServer::message_ptr makeMessage(const std::string& payload) {
    const MsgManager::ptr manager = websocketpp::lib::make_shared<MsgManager>();
    WsServer::message_ptr msg = manager->get_message(
        websocketpp::frame::opcode::text, payload.size());
    msg->set_payload(payload);
    return msg;
}

}  // namespace

struct WebSocketServerTestPeer {
    static ConnectionRegistry& registry(WebSocketServer& server) {
        return server.registry_;
    }

    static void invokeOnMessage(WebSocketServer& server, ConnectionHdl hdl,
                                const std::string& payload) {
        server.onMessage(hdl, makeMessage(payload));
    }

    static void invokeOnClose(WebSocketServer& server, ConnectionHdl hdl) {
        server.onClose(hdl);
    }
};

TEST_CASE("WebSocketServer onMessage safety net survives injected throw") {
    WebSocketServer server(std::make_unique<FakeUserRepository>());
    ConnectionRegistry& registry = WebSocketServerTestPeer::registry(server);

    std::shared_ptr<void> aliveA;
    std::shared_ptr<void> aliveB;
    ConnectionHdl a = makeHdl(aliveA);
    ConnectionHdl b = makeHdl(aliveB);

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
    ConnectionHdl thrower = makeHdl(aliveThrow);
    ConnectionHdl keeper = makeHdl(aliveKeep);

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
