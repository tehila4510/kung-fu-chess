#include "doctest.h"

#include "FakeUserRepository.h"
#include "auth/UserService.h"
#include "server/AuthControlBridge.h"
#include "server/AuthSeatCommandBridge.h"
#include "server/ConnectionRegistry.h"
#include "server/EdgeInboxBridge.h"
#include "server/EdgeRoomUpdateBridge.h"
#include "server/MatchCoordinator.h"
#include "server/RedisRoomCommandRelay.h"
#include "server/RoomManager.h"
#include "server/redis/GameAllocator.h"
#include "server/redis/InMemoryMatchmakingQueue.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"
#include "server/redis/RedisClient.h"
#include "server/redis/RoomPubSubChannels.h"
#include "server/redis/RoomPubSubEnvelopes.h"
#include "server/redis/ControlPubSubEnvelopes.h"
#include "server/redis/SessionTicketService.h"

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <functional>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

const char* redisTestUrl() {
    const char* url = std::getenv("KFC_REDIS_TEST_URL");
    if (url != nullptr && url[0] != '\0') {
        return url;
    }
    return nullptr;
}

ConnectionHdl makeHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}

}  // namespace

TEST_CASE("Room Pub/Sub channel helpers") {
    CHECK(roomCommandChannel("42") == "room:42");
    CHECK(roomUpdatesChannel("42") == "room:42:updates");
    CHECK(isRoomUpdatesChannel("room:42:updates"));
    CHECK_FALSE(isRoomUpdatesChannel("room:42"));
    CHECK(parseRoomIdFromCommandChannel("room:7").value() == "7");
    CHECK_FALSE(parseRoomIdFromCommandChannel("room:7:updates").has_value());
    CHECK(parseRoomIdFromUpdatesChannel("room:7:updates").value() == "7");
}

TEST_CASE("Seat command + room updates envelope round-trip") {
    SeatCommandEnvelope cmd;
    cmd.roomId = "3";
    cmd.userId = 9;
    cmd.edgeId = "edge-a";
    cmd.wire = "STATE";
    const auto parsedCmd =
        parseSeatCommandEnvelope(serializeSeatCommandEnvelope(cmd));
    REQUIRE(parsedCmd.has_value());
    CHECK(parsedCmd->roomId == "3");
    CHECK(parsedCmd->userId == 9);
    CHECK(parsedCmd->edgeId == "edge-a");
    CHECK(parsedCmd->wire == "STATE");

    RoomUpdatesEnvelope updates;
    updates.roomId = "3";
    updates.payloads.push_back(OutboundMessage{9, "{\"type\":\"state\"}"});
    const auto parsedUp =
        parseRoomUpdatesEnvelope(serializeRoomUpdatesEnvelope(updates));
    REQUIRE(parsedUp.has_value());
    CHECK(parsedUp->roomId == "3");
    REQUIRE(parsedUp->payloads.size() == 1);
    CHECK(parsedUp->payloads[0].userId == 9);
    CHECK(parsedUp->payloads[0].payload == "{\"type\":\"state\"}");
}

TEST_CASE("Control inbox envelope round-trip") {
    CHECK(authInboxChannel("auth-1") == "auth:auth-1:inbox");
    CHECK(edgeInboxChannel("edge-1") == "edge:edge-1:inbox");

    AuthInboxEnvelope auth;
    auth.type = "play";
    auth.userId = 7;
    auth.edgeId = "edge-1";
    auth.username = "alice";
    auth.rating = 1500;
    const auto parsedAuth =
        parseAuthInboxEnvelope(serializeAuthInboxEnvelope(auth));
    REQUIRE(parsedAuth.has_value());
    CHECK(parsedAuth->type == "play");
    CHECK(parsedAuth->userId == 7);
    CHECK(parsedAuth->edgeId == "edge-1");
    CHECK(parsedAuth->username == "alice");
    CHECK(parsedAuth->rating == 1500);

    EdgeInboxEnvelope edge;
    EdgeClientDirective d;
    d.userId = 7;
    d.setState = "seated";
    d.matchId = 3;
    d.color = 'W';
    d.messages.push_back("{\"type\":\"welcome\"}");
    edge.directives.push_back(d);
    const auto parsedEdge =
        parseEdgeInboxEnvelope(serializeEdgeInboxEnvelope(edge));
    REQUIRE(parsedEdge.has_value());
    REQUIRE(parsedEdge->directives.size() == 1);
    CHECK(parsedEdge->directives[0].userId == 7);
    CHECK(parsedEdge->directives[0].setState == "seated");
    CHECK(parsedEdge->directives[0].matchId == 3);
    CHECK(parsedEdge->directives[0].color == 'W');
    REQUIRE(parsedEdge->directives[0].messages.size() == 1);
}

TEST_CASE("Redis seated command → Auth → updates fan-out (gated)") {
    const char* url = redisTestUrl();
    if (url == nullptr) {
        MESSAGE("skipped: set KFC_REDIS_TEST_URL to run Redis seat-relay IT");
        return;
    }

    FakeUserRepository repo;
    UserService users(repo);
    ConnectionRegistry registry;
    std::ostringstream moveLog;
    std::ostringstream soundOut;
    InMemorySessionTicketStore ticketStore;
    SessionTicketService tickets("test-session-ticket-secret", ticketStore);
    InMemoryRoutingStore routing;
    GameAllocator allocator(routing);
    routing.registerContainer("auth-test");
    RoomManager rooms(registry, users, tickets, routing, allocator, moveLog,
                      "assets/sounds", soundOut);

    std::shared_ptr<void> aliveW;
    std::shared_ptr<void> aliveB;
    ConnectionHdl white = makeHdl(aliveW);
    ConnectionHdl black = makeHdl(aliveB);
    registry.registerConnection(white);
    registry.registerConnection(black);
    registry.setAuthenticated(white, "alice", 1500, 101);
    registry.setAuthenticated(black, "bob", 1500, 202);
    const auto welcome = rooms.createMatch(white, black, false);
    REQUIRE_FALSE(welcome.empty());

    const ClientConn* whiteClient = registry.getClient(white);
    REQUIRE(whiteClient != nullptr);
    REQUIRE(whiteClient->matchId >= 0);
    const std::string roomId = std::to_string(whiteClient->matchId);
    registry.setRoomBound(white, roomId);
    registry.setRoomBound(black, roomId);

    RedisClient publisher(url);

    std::mutex mu;
    std::condition_variable cv;
    bool gotUpdate = false;
    std::vector<OutboundMessage> delivered;

    AuthSeatCommandBridge auth(
        publisher, url, rooms,
        [](std::function<void()> fn) { fn(); }, nullptr);
    auth.start();

    EdgeRoomUpdateBridge edge(
        url, [](std::function<void()> fn) { fn(); },
        [&](const std::vector<OutboundMessage>& messages) {
            {
                std::lock_guard<std::mutex> lock(mu);
                delivered = messages;
                gotUpdate = true;
            }
            cv.notify_one();
        },
        nullptr);
    edge.start();

    // Give PSUBSCRIBE a moment to register.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));

    RedisRoomCommandRelay relay(publisher, "edge-test");
    SeatCommandRequest req;
    req.roomId = roomId;
    req.userId = 101;
    req.wire = "STATE";
    const RoomCommandResult published = relay.sendSeatCommand(req);
    CHECK(published.errorReason.empty());
    CHECK(published.messages.empty());

    {
        std::unique_lock<std::mutex> lock(mu);
        REQUIRE(cv.wait_for(lock, std::chrono::seconds(3),
                            [&] { return gotUpdate; }));
    }
    CHECK_FALSE(delivered.empty());
    bool sawWhite = false;
    for (const OutboundMessage& msg : delivered) {
        if (msg.userId == 101 && !msg.payload.empty()) {
            sawWhite = true;
        }
    }
    CHECK(sawWhite);

    edge.stop();
    auth.stop();
}

TEST_CASE("Redis control-plane PLAY → searching via auth/edge inboxes (gated)") {
    const char* url = redisTestUrl();
    if (url == nullptr) {
        MESSAGE("skipped: set KFC_REDIS_TEST_URL to run Redis control-plane IT");
        return;
    }

    FakeUserRepository repo;
    UserService users(repo);
    ConnectionRegistry registry;
    std::ostringstream moveLog;
    std::ostringstream soundOut;
    InMemorySessionTicketStore ticketStore;
    SessionTicketService tickets("test-session-ticket-secret", ticketStore);
    InMemoryRoutingStore routing;
    GameAllocator allocator(routing);
    const std::string authId = "auth-smoke";
    const std::string edgeId = "edge-smoke";
    routing.registerContainer(authId);
    routing.setUserEdge(77, edgeId);

    RoomManager rooms(registry, users, tickets, routing, allocator, moveLog,
                      "assets/sounds", soundOut);
    InMemoryMatchmakingQueue queue;
    MatchCoordinator matchCoordinator(registry, queue);
    RedisClient publisher(url);

    std::shared_ptr<void> alive;
    ConnectionHdl hdl = makeHdl(alive);
    registry.registerConnection(hdl);
    registry.setAuthenticated(hdl, "solo", 1500, 77);

    std::mutex mu;
    std::condition_variable cv;
    bool gotSearching = false;
    std::string gotPayload;

    AuthControlBridge auth(publisher, url, routing, matchCoordinator, rooms,
                           authId, [](std::function<void()> fn) { fn(); },
                           nullptr);
    auth.start();

    EdgeInboxBridge edge(
        url, registry, edgeId, [](std::function<void()> fn) { fn(); },
        [&](std::int64_t userId, const std::string& payload) {
            if (userId != 77) {
                return;
            }
            {
                std::lock_guard<std::mutex> lock(mu);
                if (payload.find("searching") != std::string::npos) {
                    gotPayload = payload;
                    gotSearching = true;
                }
            }
            cv.notify_one();
        },
        nullptr);
    edge.start();

    std::this_thread::sleep_for(std::chrono::milliseconds(150));

    AuthInboxEnvelope play;
    play.type = "play";
    play.userId = 77;
    play.edgeId = edgeId;
    play.username = "solo";
    play.rating = 1500;
    REQUIRE(publishAuthInbox(publisher, authId, play));

    {
        std::unique_lock<std::mutex> lock(mu);
        REQUIRE(cv.wait_for(lock, std::chrono::seconds(3),
                            [&] { return gotSearching; }));
    }
    CHECK(gotPayload.find("searching") != std::string::npos);
    CHECK(queue.contains(77));
    CHECK(registry.getClient(hdl)->state == ClientState::Queued);

    edge.stop();
    auth.stop();
}
