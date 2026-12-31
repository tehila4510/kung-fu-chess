#include "doctest.h"
#include "FakeUserRepository.h"
#include "auth/UserService.h"
#include "server/AuthControlBridge.h"
#include "server/redis/GameAllocator.h"
#include "server/redis/InMemoryMatchmakingQueue.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"
#include "server/redis/RoomPubSubChannels.h"
#include "server/redis/SessionTicketService.h"

#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

struct AuthControlBridgeTestPeer {
    static void handle(AuthControlBridge& bridge,
                       const AuthInboxEnvelope& envelope) {
        bridge.handleEnvelope(envelope);
    }
};

namespace {

struct Published {
    std::string channel;
    std::string message;
};

class RecordingPublisher : public IMessagePublisher {
public:
    std::vector<Published> published;

    std::int64_t publish(const std::string& channel,
                         const std::string& message) override {
        published.push_back({channel, message});
        return 1;
    }
};

struct BridgeFixture {
    FakeUserRepository repo;
    UserService users{repo};
    ConnectionRegistry registry;
    InMemoryRoutingStore routing;
    InMemorySessionTicketStore ticketStore;
    SessionTicketService tickets{"test-secret", ticketStore};
    GameAllocator allocator{routing};
    InMemoryMatchmakingQueue queue;
    MatchCoordinator coordinator{registry, queue};
    std::ostringstream moveLog;
    std::ostringstream soundLog;
    RoomManager rooms{registry, users,   tickets,        routing,
                      allocator, moveLog, "assets/sounds", soundLog};
    RecordingPublisher publisher;
    AuthControlBridge bridge{publisher, "redis://127.0.0.1:1", routing,
                             coordinator, rooms, "auth-1", nullptr};

    // Seats alice (1, White) and bob (2, Black) in room "1".
    BridgeFixture() {
        repo.insertUser("alice", "hash", 1200);  // userId 1
        repo.insertUser("bob", "hash", 1200);    // userId 2
        routing.registerContainer("auth-1");
        routing.setUserEdge(1, "edge-1");
        routing.setUserEdge(2, "edge-1");
        send("create_room", 1, "alice", "", "PAIR1");
        send("join_room", 2, "bob", "", "PAIR1");
        publisher.published.clear();
    }

    void send(const std::string& type, std::int64_t userId,
              const std::string& username, const std::string& roomId = "",
              const std::string& code = "") {
        AuthInboxEnvelope envelope;
        envelope.type = type;
        envelope.userId = userId;
        envelope.edgeId = "edge-1";
        envelope.username = username;
        envelope.rating = 1200;
        envelope.roomId = roomId;
        envelope.code = code;
        AuthControlBridgeTestPeer::handle(bridge, envelope);
    }

    // Every message must reach its user once, and only through the edge inbox.
    void checkDeliveredOnce() const {
        std::map<std::pair<std::int64_t, std::string>, int> deliveries;
        for (const Published& item : publisher.published) {
            CHECK_FALSE(isRoomUpdatesChannel(item.channel));
            const auto envelope = parseEdgeInboxEnvelope(item.message);
            if (!envelope.has_value()) {
                continue;
            }
            for (const EdgeClientDirective& directive : envelope->directives) {
                for (const std::string& message : directive.messages) {
                    ++deliveries[{directive.userId, message}];
                }
            }
        }
        REQUIRE_FALSE(deliveries.empty());
        for (const auto& delivery : deliveries) {
            CHECK(delivery.second == 1);
        }
    }
};

}  // namespace

TEST_CASE("AuthControlBridge delivers each room message once") {
    BridgeFixture fixture;

    SUBCASE("resign") {
        fixture.send("resign", 1, "alice", "1");
        fixture.checkDeliveredOnce();
    }

    SUBCASE("leave while seated") {
        fixture.send("leave_room", 1, "alice", "1");
        fixture.checkDeliveredOnce();
    }

    SUBCASE("disconnect and rebind") {
        fixture.routing.clearUserEdge(1);
        fixture.send("disconnect", 1, "alice", "1");
        fixture.checkDeliveredOnce();

        fixture.publisher.published.clear();
        fixture.routing.setUserEdge(1, "edge-1");
        fixture.send("rebind", 1, "alice");
        fixture.checkDeliveredOnce();
    }
}

// Auth holds the match but no connections: its updates must still name viewers.
TEST_CASE("AuthControlBridge viewers receive the room updates") {
    BridgeFixture fixture;
    fixture.repo.insertUser("carol", "hash", 1200);  // userId 3
    fixture.routing.setUserEdge(3, "edge-2");
    fixture.send("join_room", 3, "carol", "", "PAIR1");
    const auto now = std::chrono::steady_clock::now();

    const auto countFor = [](const std::vector<OutboundMessage>& messages,
                             std::int64_t userId) {
        int count = 0;
        for (const OutboundMessage& message : messages) {
            if (message.userId == userId) {
                ++count;
            }
        }
        return count;
    };

    SUBCASE("after a move") {
        const RoomCommandResult moved =
            fixture.rooms.handleSeatedCommandByUserId("1", 1, "WMe2e4", now);
        REQUIRE(moved.errorReason.empty());
        CHECK(countFor(moved.messages, 3) == 1);
    }

    SUBCASE("on the periodic tick, once per viewer even after joining twice") {
        fixture.send("join_room", 3, "carol", "", "PAIR1");
        const auto later =
            now + std::chrono::milliseconds(MatchRoom::stateResyncMs() + 1000);
        const auto batches = fixture.rooms.tickAllGrouped(later);
        REQUIRE(batches.size() == 1);
        CHECK(countFor(batches.front().messages, 3) == 1);
    }
}
