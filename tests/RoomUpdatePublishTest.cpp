#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"
#include "server/RoomUpdatePublisher.h"
#include "server/redis/RoomPubSubChannels.h"

#include <chrono>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

class RecordingPublisher : public IMessagePublisher {
    std::vector<std::string>& channels_;

public:
    explicit RecordingPublisher(std::vector<std::string>& channels)
        : channels_(channels) {}

    std::int64_t publish(const std::string& channel,
                         const std::string& /*message*/) override {
        channels_.push_back(channel);
        return 1;
    }
};

class AcceptingTransport : public IClientTransport {
public:
    bool send(ConnectionHdl /*hdl*/, const std::string& /*payload*/) override {
        return true;
    }
};

}  // namespace

TEST_CASE("publishRoomUpdates publishes once and skips empty input") {
    std::vector<std::string> channels;
    RecordingPublisher publisher(channels);
    OutboundMessage message;
    message.userId = 1;
    message.payload = "x";

    publishRoomUpdates(publisher, "", {message});
    publishRoomUpdates(publisher, "5", {});
    CHECK(channels.empty());

    publishRoomUpdates(publisher, "5", {message, message});
    REQUIRE(channels.size() == 1);
    CHECK(channels[0] == roomUpdatesChannel("5"));
}

TEST_CASE("An Auth tick publishes each room update exactly once") {
    std::vector<std::string> channels;
    WebSocketServer server(std::make_unique<FakeUserRepository>(), nullptr,
                           std::make_unique<AcceptingTransport>(),
                           std::make_unique<RecordingPublisher>(channels));
    ConnectionRegistry& registry = WebSocketServerTestPeer::registry(server);

    std::shared_ptr<void> aliveA;
    std::shared_ptr<void> aliveB;
    const ConnectionHdl a = makeTestHdl(aliveA);
    const ConnectionHdl b = makeTestHdl(aliveB);
    registry.registerConnection(a);
    registry.setAuthenticated(a, "alice", 1200, 1);
    registry.registerConnection(b);
    registry.setAuthenticated(b, "bob", 1200, 2);
    WebSocketServerTestPeer::invokeOnMessage(server, a, "CREATE_ROOM once1");
    WebSocketServerTestPeer::invokeOnMessage(server, b, "JOIN_ROOM once1");
    WebSocketServerTestPeer::invokeOnMessage(server, a, "WMe2e4");

    WebSocketServerTestPeer::setRole(server, ServerRole::Auth);
    channels.clear();
    // Longer than the resend interval, so this tick has something to publish.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));
    WebSocketServerTestPeer::invokeTickWithDueReport(server);

    REQUIRE(channels.size() == 1);
    CHECK(channels[0] == roomUpdatesChannel("1"));
}
