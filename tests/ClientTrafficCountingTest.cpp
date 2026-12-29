#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"
#include "server/CountingClientTransport.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct FakeTransportState {
    bool succeed = true;
    bool throwOnSend = false;
    std::vector<std::string> sent;
};

class FakeTransport : public IClientTransport {
    FakeTransportState& state_;

public:
    explicit FakeTransport(FakeTransportState& state) : state_(state) {}

    bool send(ConnectionHdl /*hdl*/, const std::string& payload) override {
        if (state_.throwOnSend) {
            throw std::runtime_error("send failed");
        }
        state_.sent.push_back(payload);
        return state_.succeed;
    }
};

std::unique_ptr<WebSocketServer> makeServer(FakeTransportState& state) {
    return std::make_unique<WebSocketServer>(
        std::make_unique<FakeUserRepository>(), nullptr,
        std::make_unique<FakeTransport>(state));
}

}  // namespace

TEST_CASE("CountingClientTransport records only successful sends") {
    FakeTransportState state;
    TrafficStats stats;
    CountingClientTransport transport(std::make_unique<FakeTransport>(state),
                                      stats);
    std::shared_ptr<void> alive;
    const ConnectionHdl hdl = makeTestHdl(alive);

    SUBCASE("success is forwarded and counted") {
        CHECK(transport.send(hdl, "hello"));
        REQUIRE(state.sent.size() == 1);
        CHECK(state.sent[0] == "hello");
        CHECK(stats.snapshot().clientOut.messages == 1);
        CHECK(stats.snapshot().clientOut.bytes == 5);
    }

    SUBCASE("failure is not counted") {
        state.succeed = false;
        CHECK_FALSE(transport.send(hdl, "hello"));
        CHECK(stats.snapshot().clientOut.messages == 0);
    }

    SUBCASE("a throwing inner transport is not counted") {
        state.throwOnSend = true;
        CHECK_THROWS_AS(transport.send(hdl, "hello"), std::runtime_error);
        CHECK(stats.snapshot().clientOut.messages == 0);
    }

    SUBCASE("tick messages are counted in both columns") {
        CHECK(transport.send(hdl, R"({"reason":"tick"})"));
        CHECK(stats.snapshot().clientOut.messages == 1);
        CHECK(stats.snapshot().clientOutTick.messages == 1);
    }
}

TEST_CASE("CountingClientTransport rejects a null inner transport") {
    TrafficStats stats;
    CHECK_THROWS_AS(CountingClientTransport(nullptr, stats),
                    std::invalid_argument);
}

TEST_CASE("WebSocketServer counts inbound and outbound client messages") {
    FakeTransportState state;
    const auto server = makeServer(state);
    std::shared_ptr<void> alive;
    const ConnectionHdl hdl = makeTestHdl(alive);
    ConnectionRegistry& registry = WebSocketServerTestPeer::registry(*server);
    registry.registerConnection(hdl);
    registry.setAuthenticated(hdl, "alice", 1200, 1);

    const std::string command = "CREATE_ROOM count1";
    WebSocketServerTestPeer::invokeOnMessage(*server, hdl, command);

    const TrafficSnapshot snap = WebSocketServerTestPeer::traffic(*server);
    CHECK(snap.clientIn.messages == 1);
    CHECK(snap.clientIn.bytes == command.size());
    REQUIRE(state.sent.size() == 1);
    CHECK(snap.clientOut.messages == 1);
    CHECK(snap.clientOut.bytes == state.sent[0].size());
}

TEST_CASE("WebSocketServer does not count a failed send") {
    FakeTransportState state;
    state.succeed = false;
    const auto server = makeServer(state);
    std::shared_ptr<void> alive;
    const ConnectionHdl hdl = makeTestHdl(alive);
    ConnectionRegistry& registry = WebSocketServerTestPeer::registry(*server);
    registry.registerConnection(hdl);
    registry.setAuthenticated(hdl, "alice", 1200, 1);

    WebSocketServerTestPeer::invokeOnMessage(*server, hdl, "CREATE_ROOM count2");

    const TrafficSnapshot snap = WebSocketServerTestPeer::traffic(*server);
    CHECK(state.sent.size() == 1);
    CHECK(snap.clientOut.messages == 0);
    CHECK(snap.clientIn.messages == 1);
}

TEST_CASE("WebSocketServer does not count messages for users not connected") {
    FakeTransportState state;
    const auto server = makeServer(state);

    OutboundMessage unknownUser;
    unknownUser.userId = 999;
    unknownUser.payload = "x";
    OutboundMessage noUser;
    noUser.payload = "y";
    WebSocketServerTestPeer::invokeSendAll(*server, {unknownUser, noUser});

    CHECK(state.sent.empty());
    CHECK(WebSocketServerTestPeer::traffic(*server).clientOut.messages == 0);
}
