// Characterization tests for WebSocketServer::onMessage: they pin down what the
// server does today, so the planned split can be checked against them.
#include "doctest.h"
#include "FakeUserRepository.h"
#include "WebSocketServerTestPeer.h"
#include "server/redis/ControlPubSubEnvelopes.h"
#include "server/redis/RoomPubSubChannels.h"

#include <nlohmann/json.hpp>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

using Labels = std::vector<std::string>;

struct SentMessage {
    ConnectionHdl hdl;
    std::string payload;
};

class RecordingTransport : public IClientTransport {
    std::vector<SentMessage>& sent_;

public:
    explicit RecordingTransport(std::vector<SentMessage>& sent) : sent_(sent) {}

    bool send(ConnectionHdl hdl, const std::string& payload) override {
        sent_.push_back({hdl, payload});
        return true;
    }
};

using Published = std::vector<std::pair<std::string, std::string>>;

class RecordingPublisher : public IMessagePublisher {
    Published& published_;

public:
    explicit RecordingPublisher(Published& published) : published_(published) {}

    std::int64_t publish(const std::string& channel,
                         const std::string& message) override {
        published_.emplace_back(channel, message);
        return 1;
    }
};

// "error:<reason>", "state:<status>:<reason>" or just the message type.
std::string labelOf(const std::string& payload) {
    const nlohmann::json root = nlohmann::json::parse(payload);
    const std::string type = root.value("type", "");
    if (type == "error") {
        return type + ":" + root.value("reason", "");
    }
    if (type == "state") {
        return type + ":" + root.value("status", "") + ":" +
               root.value("reason", "");
    }
    return type;
}

struct Fixture {
    std::vector<SentMessage> sent;
    Published published;
    WebSocketServer server{std::make_unique<FakeUserRepository>(), nullptr,
                           std::make_unique<RecordingTransport>(sent),
                           std::make_unique<RecordingPublisher>(published)};
    std::map<std::string, std::shared_ptr<void>> alive;
    std::map<std::string, ConnectionHdl> hdls;

    Fixture() {
        WebSocketServerTestPeer::setRole(server, ServerRole::Monolith);
    }

    ConnectionRegistry& registry() {
        return WebSocketServerTestPeer::registry(server);
    }

    ConnectionHdl connect(const std::string& name) {
        const ConnectionHdl hdl = makeTestHdl(alive[name]);
        hdls[name] = hdl;
        registry().registerConnection(hdl);
        return hdl;
    }

    // Real AUTH, so the user exists when a finished match updates ratings.
    void login(const std::string& name) {
        connect(name);
        send(name, "AUTH " + name + " secret");
        REQUIRE(client(name).state == ClientState::Authenticated);
        sent.clear();
    }

    void send(const std::string& name, const std::string& line) {
        WebSocketServerTestPeer::invokeOnMessage(server, hdls.at(name), line);
    }

    const ClientConn& client(const std::string& name) {
        return *registry().getClient(hdls.at(name));
    }

    Labels received(const std::string& name) {
        const ConnectionHdl target = hdls.at(name);
        const std::owner_less<ConnectionHdl> less;
        Labels out;
        for (const SentMessage& message : sent) {
            if (!less(message.hdl, target) && !less(target, message.hdl)) {
                out.push_back(labelOf(message.payload));
            }
        }
        return out;
    }

    // Sends one command and returns only what it produced for `name`.
    Labels reply(const std::string& name, const std::string& line) {
        sent.clear();
        send(name, line);
        return received(name);
    }

    // Host (White) and guest (Black) seated and bound through a private room.
    void seatPrivateMatch() {
        login("host");
        login("guest");
        send("host", "CREATE_ROOM game1");
        send("guest", "JOIN_ROOM game1");
        sent.clear();
    }

    // Both seated through PLAY, so neither is bound yet.
    void seatByPlay() {
        login("host");
        login("guest");
        send("host", "PLAY");
        send("guest", "PLAY");
    }

    std::string ticketFor(const std::string& name) {
        const ConnectionHdl target = hdls.at(name);
        const std::owner_less<ConnectionHdl> less;
        for (const SentMessage& message : sent) {
            if (less(message.hdl, target) || less(target, message.hdl)) {
                continue;
            }
            const auto root = nlohmann::json::parse(message.payload);
            if (root.contains("sessionTicket")) {
                return root.value("sessionTicket", "");
            }
        }
        return {};
    }

    void useEdge(const std::string& authId = "auth-1") {
        WebSocketServerTestPeer::setRole(server, ServerRole::Edge);
        WebSocketServerTestPeer::setAuthContainerId(server, authId);
    }

    AuthInboxEnvelope onlyEnvelope() {
        REQUIRE(published.size() == 1);
        CHECK(published[0].first == authInboxChannel("auth-1"));
        const auto envelope = parseAuthInboxEnvelope(published[0].second);
        REQUIRE(envelope.has_value());
        return *envelope;
    }
};

}  // namespace

TEST_CASE("Routing: an unknown connection gets nothing") {
    Fixture f;
    std::shared_ptr<void> alive;
    WebSocketServerTestPeer::invokeOnMessage(f.server, makeTestHdl(alive),
                                             "PLAY");
    CHECK(f.sent.empty());
}

TEST_CASE("Routing: before AUTH") {
    Fixture f;
    f.connect("zoe");

    SUBCASE("any other command asks for AUTH") {
        CHECK(f.reply("zoe", "PLAY") == Labels{"error:auth_required"});
        CHECK(f.client("zoe").state == ClientState::PendingAuth);
    }
    SUBCASE("malformed AUTH") {
        CHECK(f.reply("zoe", "AUTH zoe") == Labels{"error:invalid_auth"});
    }
    SUBCASE("successful AUTH") {
        CHECK(f.reply("zoe", "AUTH zoe secret") == Labels{"auth_ok"});
        CHECK(f.client("zoe").state == ClientState::Authenticated);
        CHECK(f.published.empty());
    }
    SUBCASE("a second connection of the same user is refused") {
        f.send("zoe", "AUTH zoe secret");
        f.connect("zoe2");
        CHECK(f.reply("zoe2", "AUTH zoe secret") ==
              Labels{"error:already_logged_in"});
    }
    SUBCASE("AUTH on an Edge also asks Auth for a rebind") {
        f.useEdge();
        CHECK(f.reply("zoe", "AUTH zoe secret") == Labels{"auth_ok"});
        const AuthInboxEnvelope envelope = f.onlyEnvelope();
        CHECK(envelope.type == "rebind");
        CHECK(envelope.username == "zoe");
    }
}

TEST_CASE("Routing: lobby room commands") {
    Fixture f;
    f.login("host");

    SUBCASE("CREATE_ROOM with a code") {
        CHECK(f.reply("host", "CREATE_ROOM abc") == Labels{"room_waiting"});
        CHECK(f.client("host").roomCode == "ABC");
    }
    SUBCASE("CREATE_ROOM without a code generates one") {
        std::string line;
        SUBCASE("bare") { line = "CREATE_ROOM"; }
        SUBCASE("trailing space") { line = "CREATE_ROOM "; }
        CHECK(f.reply("host", line) == Labels{"room_waiting"});
        CHECK(f.client("host").roomCode.size() == 6);
    }
    SUBCASE("bad CREATE_ROOM forms") {
        std::string line;
        SUBCASE("glued suffix") { line = "CREATE_ROOMx"; }
        SUBCASE("glued underscore") { line = "CREATE_ROOM_"; }
        SUBCASE("too short") { line = "CREATE_ROOM ab"; }
        CHECK(f.reply("host", line) == Labels{"error:invalid_room_code"});
        CHECK(f.client("host").state == ClientState::Authenticated);
    }
    SUBCASE("bad JOIN_ROOM forms") {
        std::string line;
        SUBCASE("bare") { line = "JOIN_ROOM"; }
        SUBCASE("trailing space") { line = "JOIN_ROOM "; }
        SUBCASE("glued code") { line = "JOIN_ROOMabc"; }
        CHECK(f.reply("host", line) == Labels{"error:invalid_room_code"});
    }
    SUBCASE("JOIN_ROOM of a missing room") {
        CHECK(f.reply("host", "JOIN_ROOM nope1") ==
              Labels{"error:room_not_found"});
    }
    SUBCASE("LEAVE_ROOM with no room") {
        CHECK(f.reply("host", "LEAVE_ROOM") == Labels{"error:not_seated"});
    }
    SUBCASE("while waiting in a room") {
        f.send("host", "CREATE_ROOM abc");
        CHECK(f.reply("host", "PLAY") == Labels{"error:already_in_room"});
        CHECK(f.reply("host", "CREATE_ROOM def") ==
              Labels{"error:already_in_room"});
        CHECK(f.reply("host", "JOIN_ROOM abc") ==
              Labels{"error:already_in_room"});
        CHECK(f.reply("host", "LEAVE_ROOM") == Labels{"room_left"});
        CHECK(f.client("host").state == ClientState::Authenticated);
    }
    SUBCASE("unknown commands") {
        std::string line;
        SUBCASE("a move") { line = "WMe2e4"; }
        SUBCASE("PLAY with a space") { line = "PLAY "; }
        SUBCASE("BIND_ROOM") { line = "BIND_ROOM 1 ticket"; }
        SUBCASE("empty") { line = ""; }
        CHECK(f.reply("host", line) == Labels{"error:not_seated"});
    }
}

TEST_CASE("Routing: PLAY on the monolith") {
    Fixture f;
    f.login("host");
    CHECK(f.reply("host", "PLAY") == Labels{"searching"});
    CHECK(f.client("host").state == ClientState::Queued);

    SUBCASE("while searching") {
        CHECK(f.reply("host", "PLAY") == Labels{"error:already_searching"});
        CHECK(f.reply("host", "CREATE_ROOM abc") ==
              Labels{"error:already_searching"});
        CHECK(f.reply("host", "JOIN_ROOM abc") ==
              Labels{"error:already_searching"});
        CHECK(f.reply("host", "LEAVE_ROOM") == Labels{"error:not_seated"});
        CHECK(f.client("host").state == ClientState::Queued);
    }
    SUBCASE("a second player completes the match") {
        f.login("guest");
        f.sent.clear();
        f.send("guest", "PLAY");
        CHECK(f.received("host") == Labels{"welcome", "state:ok:welcome"});
        CHECK(f.received("guest") == Labels{"welcome", "state:ok:welcome"});
        CHECK(f.client("host").color == 'W');
        CHECK(f.client("guest").color == 'B');
        CHECK_FALSE(f.client("host").roomBound);
    }
}

TEST_CASE("Routing: a viewer") {
    Fixture f;
    f.seatPrivateMatch();
    f.login("viewer");
    CHECK(f.reply("viewer", "JOIN_ROOM game1") ==
          Labels{"welcome", "state:ok:spectate"});
    CHECK(f.client("viewer").state == ClientState::Viewer);

    SUBCASE("cannot play or change rooms") {
        std::string line;
        SUBCASE("PLAY") { line = "PLAY"; }
        SUBCASE("CREATE_ROOM") { line = "CREATE_ROOM"; }
        SUBCASE("glued CREATE_ROOM") { line = "CREATE_ROOMx"; }
        SUBCASE("JOIN_ROOM") { line = "JOIN_ROOM game1"; }
        CHECK(f.reply("viewer", line) == Labels{"error:viewer_cannot_play"});
    }
    SUBCASE("everything else is read only") {
        std::string line;
        SUBCASE("a move") { line = "WMe2e4"; }
        SUBCASE("BIND_ROOM") { line = "BIND_ROOM 1 ticket"; }
        CHECK(f.reply("viewer", line) == Labels{"error:viewer_readonly"});
    }
    SUBCASE("LEAVE_ROOM") {
        CHECK(f.reply("viewer", "LEAVE_ROOM") == Labels{"room_left"});
        CHECK(f.client("viewer").state == ClientState::Authenticated);
    }
    SUBCASE("LEAVE_ROOM on an Edge is decided by Auth") {
        f.useEdge();
        CHECK(f.reply("viewer", "LEAVE_ROOM").empty());
        CHECK(f.onlyEnvelope().type == "leave_room");
        CHECK(f.client("viewer").state == ClientState::Viewer);
    }
    SUBCASE("closing the connection on an Edge tells Auth") {
        f.useEdge();
        const std::int64_t userId = f.client("viewer").userId;
        WebSocketServerTestPeer::invokeOnClose(f.server, f.hdls.at("viewer"));
        const AuthInboxEnvelope envelope = f.onlyEnvelope();
        CHECK(envelope.type == "disconnect");
        CHECK(envelope.userId == userId);
        CHECK(envelope.roomId.empty());
    }
}

TEST_CASE("Routing: BIND_ROOM") {
    Fixture f;
    f.seatByPlay();
    const std::string ticket = f.ticketFor("host");
    REQUIRE_FALSE(ticket.empty());

    SUBCASE("moves are refused until bound") {
        CHECK(f.reply("host", "WMe2e4") == Labels{"error:not_bound"});
    }
    SUBCASE("malformed") {
        std::string line;
        SUBCASE("no ticket") { line = "BIND_ROOM 1"; }
        SUBCASE("empty ticket") { line = "BIND_ROOM 1 "; }
        SUBCASE("no room") { line = "BIND_ROOM  x"; }
        CHECK(f.reply("host", line) == Labels{"error:invalid_ticket"});
    }
    SUBCASE("wrong room") {
        CHECK(f.reply("host", "BIND_ROOM 2 " + ticket) ==
              Labels{"error:ticket_mismatch"});
    }
    SUBCASE("a forged ticket does not bind") {
        const Labels labels = f.reply("host", "BIND_ROOM 1 forged");
        REQUIRE(labels.size() == 1);
        CHECK(labels[0].rfind("error:", 0) == 0);
        CHECK_FALSE(f.client("host").roomBound);
    }
    SUBCASE("a valid ticket binds, and repeating is harmless") {
        CHECK(f.reply("host", "BIND_ROOM 1 " + ticket) == Labels{"room_bound"});
        CHECK(f.client("host").boundRoomId == "1");
        CHECK(f.reply("host", "BIND_ROOM 1 anything") == Labels{"room_bound"});
    }
}

TEST_CASE("Routing: a seated player") {
    Fixture f;
    f.seatPrivateMatch();

    SUBCASE("a move reaches both players") {
        f.send("host", "WMe2e4");
        CHECK(f.received("host").size() == 1);
        CHECK(f.received("guest") == f.received("host"));
        CHECK(f.received("host")[0].rfind("state:ok:", 0) == 0);
    }
    SUBCASE("lobby commands go to the game and are rejected") {
        std::string line;
        SUBCASE("PLAY") { line = "PLAY"; }
        SUBCASE("CREATE_ROOM") { line = "CREATE_ROOM abc"; }
        SUBCASE("BIND_ROOM without arguments") { line = "BIND_ROOM"; }
        const Labels labels = f.reply("host", line);
        REQUIRE(labels.size() == 1);
        CHECK(labels[0].rfind("state:rejected:", 0) == 0);
    }
    SUBCASE("LEAVE_ROOM resigns") {
        f.send("host", "LEAVE_ROOM");
        CHECK(f.received("host") == Labels{"state:ok:you_resigned"});
        CHECK(f.received("guest") == Labels{"state:ok:opponent_resigned"});
        CHECK(f.client("host").state == ClientState::Authenticated);
        CHECK(f.client("guest").state == ClientState::Authenticated);
    }
}

TEST_CASE("Routing: the lobby of an Edge forwards to Auth") {
    Fixture f;
    f.login("host");
    f.useEdge();

    SUBCASE("CREATE_ROOM keeps the raw code") {
        CHECK(f.reply("host", "CREATE_ROOM abc").empty());
        const AuthInboxEnvelope envelope = f.onlyEnvelope();
        CHECK(envelope.type == "create_room");
        CHECK(envelope.code == "abc");
        CHECK(envelope.userId == f.client("host").userId);
        CHECK(envelope.username == "host");
        CHECK(envelope.rating == f.client("host").rating);
        CHECK_FALSE(envelope.edgeId.empty());
    }
    SUBCASE("JOIN_ROOM") {
        CHECK(f.reply("host", "JOIN_ROOM abc").empty());
        const AuthInboxEnvelope envelope = f.onlyEnvelope();
        CHECK(envelope.type == "join_room");
        CHECK(envelope.code == "abc");
    }
    SUBCASE("LEAVE_ROOM is forwarded even with no room") {
        CHECK(f.reply("host", "LEAVE_ROOM").empty());
        CHECK(f.onlyEnvelope().type == "leave_room");
    }
    SUBCASE("PLAY marks the player queued") {
        CHECK(f.reply("host", "PLAY").empty());
        CHECK(f.onlyEnvelope().type == "play");
        CHECK(f.client("host").state == ClientState::Queued);
        CHECK(f.reply("host", "PLAY") == Labels{"error:already_searching"});
    }
    SUBCASE("PLAY while waiting in a room") {
        f.registry().setWaitingInRoom(f.hdls.at("host"), "ABC");
        CHECK(f.reply("host", "PLAY") == Labels{"error:already_in_room"});
        CHECK(f.published.empty());
    }
    SUBCASE("bad forms are refused locally") {
        std::string line;
        SUBCASE("CREATE_ROOM") { line = "CREATE_ROOMx"; }
        SUBCASE("JOIN_ROOM") { line = "JOIN_ROOM"; }
        CHECK(f.reply("host", line) == Labels{"error:invalid_room_code"});
        CHECK(f.published.empty());
    }
    SUBCASE("unknown commands") {
        CHECK(f.reply("host", "WMe2e4") == Labels{"error:not_seated"});
        CHECK(f.published.empty());
    }
}

TEST_CASE("Routing: an Edge that cannot reach Auth") {
    Fixture f;
    f.login("host");
    f.useEdge("");

    std::string line;
    SUBCASE("create") { line = "CREATE_ROOM abc"; }
    SUBCASE("join") { line = "JOIN_ROOM abc"; }
    SUBCASE("leave") { line = "LEAVE_ROOM"; }
    SUBCASE("play") { line = "PLAY"; }
    CHECK(f.reply("host", line) == Labels{"error:relay_unavailable"});
    CHECK(f.client("host").state == ClientState::Authenticated);
}

TEST_CASE("Routing: a seated player on an Edge") {
    Fixture f;
    f.seatPrivateMatch();

    SUBCASE("LEAVE_ROOM asks Auth to resign") {
        f.useEdge();
        CHECK(f.reply("host", "LEAVE_ROOM").empty());
        const AuthInboxEnvelope envelope = f.onlyEnvelope();
        CHECK(envelope.type == "resign");
        CHECK(envelope.roomId == "1");
        CHECK(f.client("host").state == ClientState::Seated);
    }
    SUBCASE("an unbound seat resigns by match id") {
        f.useEdge();
        f.registry().clearRoomBound(f.hdls.at("host"));
        f.send("host", "LEAVE_ROOM");
        CHECK(f.onlyEnvelope().roomId == "1");
    }
    SUBCASE("LEAVE_ROOM with Auth unreachable") {
        f.useEdge("");
        CHECK(f.reply("host", "LEAVE_ROOM") ==
              Labels{"error:relay_unavailable"});
    }
}

TEST_CASE("Routing: a move on an Edge goes to the room channel") {
    Fixture f;
    f.seatPrivateMatch();
    f.useEdge();

    CHECK(f.reply("host", "WMe2e4").empty());
    REQUIRE(f.published.size() == 1);
    CHECK(f.published[0].first == roomCommandChannel("1"));
}
