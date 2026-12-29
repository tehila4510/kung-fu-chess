#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"
#include "server/CountingPublisher.h"
#include "server/EdgeInboxBridge.h"
#include "server/RedisRoomCommandRelay.h"

#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct FakePublisherState {
    bool throwOnPublish = false;
    std::vector<std::string> channels;
    std::vector<std::string> messages;
};

class FakePublisher : public IMessagePublisher {
    FakePublisherState& state_;

public:
    explicit FakePublisher(FakePublisherState& state) : state_(state) {}

    std::int64_t publish(const std::string& channel,
                         const std::string& message) override {
        if (state_.throwOnPublish) {
            throw std::runtime_error("publish failed");
        }
        state_.channels.push_back(channel);
        state_.messages.push_back(message);
        return 2;
    }
};

}  // namespace

TEST_CASE("CountingPublisher records only successful publishes") {
    FakePublisherState state;
    FakePublisher inner(state);
    TrafficStats stats;
    CountingPublisher publisher(inner, stats);

    SUBCASE("success is forwarded, counted and returns the receivers") {
        CHECK(publisher.publish("room:1", "hello") == 2);
        REQUIRE(state.messages.size() == 1);
        CHECK(state.channels[0] == "room:1");
        CHECK(state.messages[0] == "hello");
        CHECK(stats.snapshot().redisOut.messages == 1);
        CHECK(stats.snapshot().redisOut.bytes == 5);
        CHECK(stats.snapshot().clientOut.messages == 0);
    }

    SUBCASE("a failed publish propagates and is not counted") {
        state.throwOnPublish = true;
        CHECK_THROWS_AS(publisher.publish("room:1", "hello"),
                        std::runtime_error);
        CHECK(stats.snapshot().redisOut.messages == 0);
    }
}

TEST_CASE("Seat relay and auth inbox publishes are counted") {
    FakePublisherState state;
    FakePublisher inner(state);
    TrafficStats stats;
    CountingPublisher publisher(inner, stats);

    RedisRoomCommandRelay relay(publisher, "edge-1");
    SeatCommandRequest request;
    request.userId = 7;
    request.roomId = "1";
    request.wire = "WMe2e4";
    CHECK(relay.sendSeatCommand(request).errorReason.empty());

    AuthInboxEnvelope envelope;
    envelope.type = "play";
    envelope.userId = 7;
    CHECK(publishAuthInbox(publisher, "auth-1", envelope));

    REQUIRE(state.messages.size() == 2);
    CHECK(stats.snapshot().redisOut.messages == 2);
    CHECK(stats.snapshot().redisOut.bytes ==
          state.messages[0].size() + state.messages[1].size());

    state.throwOnPublish = true;
    CHECK_FALSE(publishAuthInbox(publisher, "auth-1", envelope));
    CHECK(stats.snapshot().redisOut.messages == 2);
}

TEST_CASE("WebSocketServer counts its control publishes") {
    FakePublisherState state;
    WebSocketServer server(std::make_unique<FakeUserRepository>(), nullptr,
                           nullptr, std::make_unique<FakePublisher>(state));
    WebSocketServerTestPeer::setAuthContainerId(server, "auth-1");

    AuthInboxEnvelope envelope;
    envelope.type = "play";
    envelope.userId = 7;
    CHECK(WebSocketServerTestPeer::invokePublishControl(server, envelope));

    REQUIRE(state.messages.size() == 1);
    CHECK(WebSocketServerTestPeer::traffic(server).redisOut.messages == 1);
}
