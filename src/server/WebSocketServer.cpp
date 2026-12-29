#include "server/WebSocketServer.h"

#include "auth/PostgresUserRepository.h"
#include "protocol/StateSerializer.h"
#include "server/CountingClientTransport.h"
#include "server/LocalRoomCommandRelay.h"
#include "server/RedisRoomCommandRelay.h"
#include "server/RoomUpdatePublisher.h"
#include "server/redis/ControlPubSubEnvelopes.h"
#include "server/redis/InMemoryMatchmakingQueue.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"
#include "server/redis/RedisMatchmakingQueue.h"
#include "server/redis/RedisRoutingStore.h"
#include "server/redis/RedisSessionTicketStore.h"
#include "util/Env.h"

#include <chrono>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>

namespace {

struct ClientStateHash {
    std::size_t operator()(ClientState state) const noexcept {
        return static_cast<std::size_t>(state);
    }
};

const std::unordered_map<ClientState, const char*, ClientStateHash> kClientStateLabels = {
    {ClientState::PendingAuth, "PendingAuth"},
    {ClientState::Authenticated, "Authenticated"},
    {ClientState::Queued, "Queued"},
    {ClientState::WaitingInRoom, "WaitingInRoom"},
    {ClientState::Seated, "Seated"},
    {ClientState::Viewer, "Viewer"},
};

const char* clientStateLabel(ClientState state) {
    const auto it = kClientStateLabels.find(state);
    return it != kClientStateLabels.end() ? it->second : "?";
}

std::string truncateCommand(const std::string& line) {
    constexpr std::size_t kMax = 80;
    if (line.size() <= kMax) {
        return line;
    }
    return line.substr(0, kMax) + "...";
}

std::unique_ptr<RedisClient> makeRedisIfNeeded(
    const std::unique_ptr<IRoutingStore>& injectedRouting) {
    if (injectedRouting) {
        return nullptr;
    }
#ifdef KUNGFU_SERVER_TEST
    return nullptr;
#else
    return std::make_unique<RedisClient>(redisUrl());
#endif
}

std::unique_ptr<IRoutingStore> makeRoutingStore(
    std::unique_ptr<IRoutingStore> injected,
    std::unique_ptr<RedisClient>& redis) {
    if (injected) {
        return injected;
    }
    if (redis) {
        return std::make_unique<RedisRoutingStore>(*redis);
    }
    return std::make_unique<InMemoryRoutingStore>();
}

std::unique_ptr<ISessionTicketStore> makeTicketStore(
    std::unique_ptr<RedisClient>& redis) {
    if (redis) {
        return std::make_unique<RedisSessionTicketStore>(*redis);
    }
    return std::make_unique<InMemorySessionTicketStore>();
}

std::unique_ptr<IMatchmakingQueue> makeMatchmakingQueue(
    std::unique_ptr<RedisClient>& redis) {
    if (redis) {
        return std::make_unique<RedisMatchmakingQueue>(*redis);
    }
    return std::make_unique<InMemoryMatchmakingQueue>();
}

}  // namespace

WebSocketServer::WebSocketServer(std::unique_ptr<IUserRepository> usersRepo,
                                 std::unique_ptr<IRoutingStore> routingStore,
                                 std::unique_ptr<IClientTransport> transport,
                                 std::unique_ptr<IMessagePublisher> publisher)
    : port_(envOrUint16("WS_PORT", 9002)),
      tickMs_(envOrInt("SERVER_TICK_MS", 50)),
      role_(serverRole()),
      logger_(envOr("SERVER_LOG_PATH", "logs/server.log")),
      usersRepo_(usersRepo
                     ? std::move(usersRepo)
                     : std::make_unique<PostgresUserRepository>(usersDatabaseUrl())),
      users_(*usersRepo_, &logger_),
      auth_(users_),
      registry_(),
      redis_(makeRedisIfNeeded(routingStore)),
      routingStore_(makeRoutingStore(std::move(routingStore), redis_)),
      ticketStore_(makeTicketStore(redis_)),
      tickets_(SessionTicketService::requireSecretFromEnv(), *ticketStore_),
      matchmakingQueue_(makeMatchmakingQueue(redis_)),
      matchCoordinator_(registry_, *matchmakingQueue_),
      allocator_(*routingStore_),
      containerId_(::containerId()),
      authContainerId_(::authContainerId()),
      roomManager_(registry_, users_, tickets_, *routingStore_, allocator_,
                   logger_.tee("MoveLog"), envOr("SOUNDS_DIR", "assets/sounds"),
                   logger_.tee("Sound"), &logger_) {
    if (!transport) {
        transport = std::make_unique<WebSocketppTransport>(server_, logger_,
                                                           running_);
    }
    clientTransport_ = std::make_unique<CountingClientTransport>(
        std::move(transport), traffic_);

    trafficReporter_ = std::make_unique<TrafficReporter>(
        traffic_, logger_, TrafficReporter::configuredIntervalMs(),
        std::chrono::steady_clock::now());

    injectedPublisher_ = std::move(publisher);
    IMessagePublisher* inner = injectedPublisher_.get();
    if (inner == nullptr) {
        inner = redis_.get();
    }
    if (inner != nullptr) {
        publisher_ = std::make_unique<CountingPublisher>(*inner, traffic_);
    }

    if ((role_ == ServerRole::Edge || role_ == ServerRole::Auth) && !redis_) {
        throw std::runtime_error(
            "SERVER_ROLE edge/auth requires REDIS_URL (hiredis)");
    }
    if (role_ == ServerRole::Edge && authContainerId_.empty()) {
        throw std::runtime_error(
            "SERVER_ROLE=edge requires AUTH_CONTAINER_ID (Auth CONTAINER_ID)");
    }

    if (role_ == ServerRole::Edge) {
        seatRelay_ =
            std::make_unique<RedisRoomCommandRelay>(*publisher_, containerId_);
    } else {
        seatRelay_ =
            std::make_unique<LocalRoomCommandRelay>(roomManager_, registry_);
    }

    // Only Auth/monolith are GameAllocator candidates.
    if (role_ != ServerRole::Edge) {
        routingStore_->registerContainer(containerId_);
        logger_.log(LogLevel::Info, "Routing",
                    "Registered authoritative container_id=" + containerId_);
    } else {
        logger_.log(LogLevel::Info, "Routing",
                    "Edge container_id=" + containerId_ +
                        " auth_container_id=" + authContainerId_);
    }

    server_.init_asio();
    server_.set_reuse_addr(true);
    server_.clear_access_channels(websocketpp::log::alevel::all);
    server_.set_access_channels(websocketpp::log::alevel::connect |
                                websocketpp::log::alevel::disconnect |
                                websocketpp::log::alevel::app);

    server_.set_open_handler([this](ConnectionHdl hdl) { onOpen(hdl); });
    server_.set_close_handler([this](ConnectionHdl hdl) { onClose(hdl); });
    server_.set_message_handler(
        [this](ConnectionHdl hdl, WsServer::message_ptr msg) { onMessage(hdl, msg); });
}

WebSocketServer::~WebSocketServer() {
    running_ = false;
    if (edgeInboxBridge_) {
        edgeInboxBridge_->stop();
        edgeInboxBridge_.reset();
    }
    if (edgeUpdateBridge_) {
        edgeUpdateBridge_->stop();
        edgeUpdateBridge_.reset();
    }
    if (authControlBridge_) {
        authControlBridge_->stop();
        authControlBridge_.reset();
    }
    if (authSeatBridge_) {
        authSeatBridge_->stop();
        authSeatBridge_.reset();
    }
    roomManager_.clear();
    if (role_ != ServerRole::Edge) {
        try {
            routingStore_->unregisterContainer(containerId_);
        } catch (...) {
            // Best-effort only (crashes leave stale registry until Step 6 TTL).
        }
    }
}

bool WebSocketServer::publishControl(const AuthInboxEnvelope& envelope) {
    if (!publisher_ || authContainerId_.empty()) {
        return false;
    }
    return publishAuthInbox(*publisher_, authContainerId_, envelope);
}

void WebSocketServer::sendJson(ConnectionHdl hdl, const std::string& payload) {
    clientTransport_->send(hdl, payload);
}

void WebSocketServer::sendAll(const std::vector<OutboundMessage>& messages) {
    for (const OutboundMessage& message : messages) {
        if (message.userId <= 0) {
            continue;
        }
        const auto hdl = registry_.hdlForUserId(message.userId);
        if (!hdl.has_value()) {
            continue;
        }
        sendJson(*hdl, message.payload);
    }
}

void WebSocketServer::onOpen(ConnectionHdl hdl) {
    // Accept all connections. Players AUTH then PLAY or CREATE/JOIN_ROOM.
    // Live-code JOIN seats Viewer spectators. Do not reject with server_full.
    registry_.registerConnection(hdl);
    sendJson(hdl, protocol::serializeAuthRequiredJson());
    std::ostringstream oss;
    oss << "Client connected — AUTH required (" << registry_.size()
        << " connected)";
    logger_.log(LogLevel::Info, "Connection", oss.str());
}

void WebSocketServer::onClose(ConnectionHdl hdl) {
    std::string player = "?";
    ClientState state = ClientState::PendingAuth;
    int matchId = -1;
    try {
        const ClientConn* clientPtr = registry_.getClient(hdl);
        if (clientPtr == nullptr) {
            return;
        }
        const ClientConn client = *clientPtr;
        player = client.username.empty() ? "?" : client.username;
        state = client.state;
        matchId = client.matchId;
        const std::int64_t userId = client.userId;

#ifdef KUNGFU_SERVER_TEST
        if (client.username == "__TEST_THROW_ON_CLOSE__") {
            throw std::runtime_error("injected onClose test failure");
        }
#endif

        if (client.userId > 0 && role_ != ServerRole::Edge) {
            matchCoordinator_.removeFromQueue(client.userId);
        }

        if (userId > 0) {
            try {
                routingStore_->clearUserEdge(userId);
            } catch (const std::exception& ex) {
                logger_.log(LogLevel::Warn, "Routing",
                            std::string("clearUserEdge failed: ") + ex.what());
            }
        }

        if (role_ == ServerRole::Edge) {
            AuthInboxEnvelope env;
            env.userId = userId;
            env.edgeId = containerId_;
            env.username = client.username;
            env.rating = client.rating;
            if (client.state == ClientState::WaitingInRoom ||
                client.state == ClientState::Queued ||
                client.state == ClientState::Seated) {
                if (client.state == ClientState::Seated && client.matchId >= 0) {
                    env.type = "disconnect";
                    env.roomId = std::to_string(client.matchId);
                } else if (client.state == ClientState::WaitingInRoom) {
                    env.type = "leave_room";
                } else {
                    env.type = "disconnect";
                }
                if (userId > 0) {
                    publishControl(env);
                }
            }
            registry_.removeConnection(hdl);
            return;
        }

        if (client.state == ClientState::WaitingInRoom) {
            roomManager_.cancelWaitingRoom(hdl);
            logger_.log(LogLevel::Info, "Room",
                        "Player " + client.username +
                            " disconnected while waiting in room — cancelled");
        } else if (client.state == ClientState::Seated && client.matchId >= 0) {
            const SoftDisconnectOutcome soft = roomManager_.markSeatDisconnected(
                client.matchId, hdl, std::chrono::steady_clock::now());
            sendAll(soft.messages);
            if (soft.kind == SoftDisconnectOutcome::Kind::SoftMarked) {
                std::ostringstream oss;
                oss << "Player " << client.username
                    << " soft-disconnected from match " << client.matchId
                    << " (20s reconnect window)";
                logger_.log(LogLevel::Info, "Match", oss.str());
            } else if (soft.kind == SoftDisconnectOutcome::Kind::DoubleDisconnect) {
                std::ostringstream oss;
                oss << "Match " << client.matchId
                    << " torn down (both players disconnected)";
                logger_.log(LogLevel::Info, "Match", oss.str());
            } else if (soft.kind == SoftDisconnectOutcome::Kind::AlreadyOver) {
                std::ostringstream oss;
                oss << "Player " << client.username
                    << " disconnected after game over (match " << client.matchId
                    << ")";
                logger_.log(LogLevel::Info, "Match", oss.str());
            }
        } else if (client.state == ClientState::Viewer && client.matchId >= 0) {
            roomManager_.removeSpectator(client.matchId, hdl);
            std::ostringstream oss;
            oss << "Viewer " << client.username << " left match " << client.matchId;
            logger_.log(LogLevel::Info, "Spectator", oss.str());
        }

        registry_.removeConnection(hdl);
    } catch (const std::exception& ex) {
        std::ostringstream oss;
        oss << "player=" << player << " state=" << clientStateLabel(state)
            << " matchId=" << matchId << " what=" << ex.what();
        logger_.log(LogLevel::Error, "Close", oss.str(), std::cerr);
        if (registry_.getClient(hdl) != nullptr) {
            registry_.removeConnection(hdl);
        }
    } catch (...) {
        std::ostringstream oss;
        oss << "player=" << player << " state=" << clientStateLabel(state)
            << " matchId=" << matchId << " what=unknown exception";
        logger_.log(LogLevel::Error, "Close", oss.str(), std::cerr);
        if (registry_.getClient(hdl) != nullptr) {
            registry_.removeConnection(hdl);
        }
    }
}

void WebSocketServer::handleBindRoom(ConnectionHdl hdl, const std::string& line) {
    ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr || client->state != ClientState::Seated ||
        client->matchId < 0) {
        sendJson(hdl, protocol::serializeErrorJson("not_seated"));
        return;
    }

    // BIND_ROOM <roomId> <sessionTicket>
    const std::string rest = line.substr(10);
    const auto space = rest.find(' ');
    if (space == std::string::npos || space == 0 || space + 1 >= rest.size()) {
        sendJson(hdl, protocol::serializeErrorJson("invalid_ticket"));
        return;
    }
    const std::string roomId = rest.substr(0, space);
    const std::string ticket = rest.substr(space + 1);
    const std::string expectedRoomId = std::to_string(client->matchId);

    if (client->roomBound && client->boundRoomId == expectedRoomId &&
        roomId == expectedRoomId) {
        sendJson(hdl, protocol::serializeRoomBoundJson(expectedRoomId));
        return;
    }

    if (roomId != expectedRoomId) {
        sendJson(hdl, protocol::serializeErrorJson("ticket_mismatch"));
        return;
    }

    const SessionTicketStatus status =
        tickets_.validate(ticket, client->userId, expectedRoomId);
    if (status != SessionTicketStatus::Ok) {
        sendJson(hdl, protocol::serializeErrorJson(toString(status)));
        return;
    }

    registry_.setRoomBound(hdl, expectedRoomId);
    sendJson(hdl, protocol::serializeRoomBoundJson(expectedRoomId));
}

void WebSocketServer::handleAuth(ConnectionHdl hdl, const std::string& line) {
    try {
        const AuthCommandResult auth = auth_.handle(line);
        if (!auth.ok) {
            sendJson(hdl, protocol::serializeErrorJson(auth.reason));
            return;
        }

        const ClientConn* client = registry_.getClient(hdl);
        if (client == nullptr) {
            return;
        }
        if (client->state != ClientState::PendingAuth) {
            sendJson(hdl, protocol::serializeErrorJson("already_authenticated"));
            return;
        }

        const RebindOutcome rebind =
            role_ == ServerRole::Edge
                ? RebindOutcome{}
                : roomManager_.tryRebind(auth.username, hdl, auth.rating,
                                         auth.userId);
        if (rebind.ok) {
            if (auth.userId > 0) {
                try {
                    routingStore_->setUserEdge(auth.userId, containerId_);
                } catch (const std::exception& ex) {
                    logger_.log(LogLevel::Warn, "Routing",
                                std::string("setUserEdge failed: ") + ex.what());
                }
            }
            sendAll(rebind.messages);
            std::ostringstream oss;
            oss << "Player " << auth.username << " rebound to match "
                << rebind.matchId << " as " << rebind.color;
            logger_.log(LogLevel::Info, "Auth", oss.str());
            return;
        }

        if (registry_.usernameAlreadyConnected(auth.username)) {
            sendJson(hdl, protocol::serializeErrorJson("already_logged_in"));
            return;
        }

        // Always Authenticated after AUTH so CREATE_ROOM / JOIN_ROOM / PLAY can
        // return real room/matchmaking errors. Spectators join later via
        // JOIN_ROOM on a live code (Viewer + MatchRoom spectator list).
        registry_.setAuthenticated(hdl, auth.username, auth.rating, auth.userId);
        if (auth.userId > 0) {
            try {
                routingStore_->setUserEdge(auth.userId, containerId_);
            } catch (const std::exception& ex) {
                logger_.log(LogLevel::Warn, "Routing",
                            std::string("setUserEdge failed: ") + ex.what());
            }
        }
        sendJson(hdl, protocol::serializeAuthOkJson(auth.username, auth.rating,
                                                    "player"));
        if (role_ == ServerRole::Edge && auth.userId > 0) {
            AuthInboxEnvelope env;
            env.type = "rebind";
            env.userId = auth.userId;
            env.edgeId = containerId_;
            env.username = auth.username;
            env.rating = auth.rating;
            publishControl(env);
        }
        std::ostringstream oss;
        oss << "Player " << auth.username << " authenticated (rating "
            << auth.rating << ")";
        logger_.log(LogLevel::Info, "Auth", oss.str());
    } catch (const std::exception& ex) {
        logger_.log(LogLevel::Error, "Auth",
                    std::string("AUTH failed: ") + ex.what(), std::cerr);
        sendJson(hdl, protocol::serializeErrorJson("runtime_error"));
    }
}

void WebSocketServer::onMessage(ConnectionHdl hdl, WsServer::message_ptr msg) {
    std::string line;
    std::string player = "?";
    ClientState state = ClientState::PendingAuth;
    int matchId = -1;
    bool wasSeated = false;
    try {
        line = msg->get_payload();
        traffic_.recordClientIn(line);
        const ClientConn* client = registry_.getClient(hdl);
        if (client == nullptr) {
            return;
        }
        player = client->username.empty() ? "?" : client->username;
        state = client->state;
        matchId = client->matchId;
        wasSeated = client->state == ClientState::Seated;

#ifdef KUNGFU_SERVER_TEST
        if (line == "__TEST_THROW__") {
            throw std::runtime_error("injected onMessage test failure");
        }
#endif

        if (client->state == ClientState::PendingAuth) {
            handleAuth(hdl, line);
            return;
        }

        if (client->state == ClientState::Viewer) {
            if (line == "LEAVE_ROOM") {
                const RoomCommandResult left = roomManager_.leaveSpectator(hdl);
                if (!left.errorReason.empty()) {
                    sendJson(hdl, protocol::serializeErrorJson(left.errorReason));
                    return;
                }
                sendAll(left.messages);
                return;
            }
            if (line == "PLAY" || line.rfind("CREATE_ROOM", 0) == 0 ||
                line.rfind("JOIN_ROOM", 0) == 0) {
                sendJson(hdl, protocol::serializeErrorJson("viewer_cannot_play"));
            } else {
                sendJson(hdl, protocol::serializeErrorJson("viewer_readonly"));
            }
            return;
        }

        const bool preSeat = client->state == ClientState::Authenticated ||
                             client->state == ClientState::Queued ||
                             client->state == ClientState::WaitingInRoom;
        if (preSeat) {
            if (role_ == ServerRole::Edge) {
                AuthInboxEnvelope env;
                env.userId = client->userId;
                env.edgeId = containerId_;
                env.username = client->username;
                env.rating = client->rating;
                if (line.rfind("CREATE_ROOM", 0) == 0) {
                    std::string code;
                    if (line.size() > 11 && line[11] == ' ') {
                        code = line.substr(12);
                    } else if (line != "CREATE_ROOM") {
                        sendJson(hdl,
                                 protocol::serializeErrorJson("invalid_room_code"));
                        return;
                    }
                    env.type = "create_room";
                    env.code = code;
                    if (!publishControl(env)) {
                        sendJson(hdl,
                                 protocol::serializeErrorJson("relay_unavailable"));
                    }
                    return;
                }
                if (line.rfind("JOIN_ROOM", 0) == 0) {
                    if (line.size() <= 10 || line[9] != ' ') {
                        sendJson(hdl,
                                 protocol::serializeErrorJson("invalid_room_code"));
                        return;
                    }
                    env.type = "join_room";
                    env.code = line.substr(10);
                    if (!publishControl(env)) {
                        sendJson(hdl,
                                 protocol::serializeErrorJson("relay_unavailable"));
                    }
                    return;
                }
                if (line == "LEAVE_ROOM") {
                    env.type = "leave_room";
                    if (!publishControl(env)) {
                        sendJson(hdl,
                                 protocol::serializeErrorJson("relay_unavailable"));
                    }
                    return;
                }
                if (line == "PLAY") {
                    if (client->state == ClientState::WaitingInRoom) {
                        sendJson(hdl,
                                 protocol::serializeErrorJson("already_in_room"));
                        return;
                    }
                    if (client->state == ClientState::Queued) {
                        sendJson(hdl,
                                 protocol::serializeErrorJson("already_searching"));
                        return;
                    }
                    registry_.setQueued(hdl);
                    env.type = "play";
                    if (!publishControl(env)) {
                        registry_.setAuthenticatedFromQueue(hdl);
                        sendJson(hdl,
                                 protocol::serializeErrorJson("relay_unavailable"));
                        return;
                    }
                    return;
                }
                sendJson(hdl, protocol::serializeErrorJson("not_seated"));
                return;
            }
            if (line.rfind("CREATE_ROOM", 0) == 0) {
                std::string code;
                if (line.size() > 11 && line[11] == ' ') {
                    code = line.substr(12);
                } else if (line != "CREATE_ROOM") {
                    sendJson(hdl, protocol::serializeErrorJson("invalid_room_code"));
                    return;
                }
                const RoomCommandResult created =
                    roomManager_.createWaitingRoom(hdl, code);
                if (!created.errorReason.empty()) {
                    sendJson(hdl, protocol::serializeErrorJson(created.errorReason));
                    return;
                }
                sendAll(created.messages);
                return;
            }
            if (line.rfind("JOIN_ROOM", 0) == 0) {
                if (line.size() <= 10 || line[9] != ' ') {
                    sendJson(hdl, protocol::serializeErrorJson("invalid_room_code"));
                    return;
                }
                const RoomCommandResult joined =
                    roomManager_.joinWaitingRoom(hdl, line.substr(10));
                if (!joined.errorReason.empty()) {
                    sendJson(hdl, protocol::serializeErrorJson(joined.errorReason));
                    return;
                }
                sendAll(joined.messages);
                return;
            }
            if (line == "LEAVE_ROOM") {
                const RoomCommandResult left = roomManager_.cancelWaitingRoom(hdl);
                if (!left.errorReason.empty()) {
                    sendJson(hdl, protocol::serializeErrorJson(left.errorReason));
                    return;
                }
                sendAll(left.messages);
                return;
            }
            if (line == "PLAY") {
                if (client->state == ClientState::WaitingInRoom) {
                    sendJson(hdl, protocol::serializeErrorJson("already_in_room"));
                    return;
                }
                const MatchPlayResult play = matchCoordinator_.play(hdl);
                if (play.kind == MatchPlayResult::Kind::Rejected) {
                    sendJson(hdl, protocol::serializeErrorJson(play.rejectReason));
                    return;
                }
                const ClientConn* after = registry_.getClient(hdl);
                if (after != nullptr) {
                    std::ostringstream oss;
                    oss << "Player " << after->username << " entered queue (rating "
                        << after->rating << ")";
                    logger_.log(LogLevel::Info, "Matchmaking", oss.str());
                }
                if (play.kind == MatchPlayResult::Kind::Searching) {
                    sendJson(hdl, protocol::serializeSearchingJson());
                    return;
                }
                sendAll(roomManager_.createMatch(play.white, play.black, true));
                return;
            }
            sendJson(hdl, protocol::serializeErrorJson("not_seated"));
            return;
        }

        if (client->state != ClientState::Seated) {
            sendJson(hdl, protocol::serializeErrorJson("not_seated"));
            return;
        }

        if (line.rfind("BIND_ROOM ", 0) == 0) {
            handleBindRoom(hdl, line);
            return;
        }

        if (line == "LEAVE_ROOM") {
            if (role_ == ServerRole::Edge) {
                AuthInboxEnvelope env;
                env.type = "resign";
                env.userId = client->userId;
                env.edgeId = containerId_;
                env.username = client->username;
                env.rating = client->rating;
                if (!client->boundRoomId.empty()) {
                    env.roomId = client->boundRoomId;
                } else if (client->matchId >= 0) {
                    env.roomId = std::to_string(client->matchId);
                }
                if (!publishControl(env)) {
                    sendJson(hdl,
                             protocol::serializeErrorJson("relay_unavailable"));
                }
                return;
            }
            const RoomCommandResult resigned = roomManager_.resignSeat(hdl);
            if (!resigned.errorReason.empty()) {
                sendJson(hdl, protocol::serializeErrorJson(resigned.errorReason));
                return;
            }
            sendAll(resigned.messages);
            return;
        }

        SeatCommandRequest seatReq;
        seatReq.userId = client->userId;
        seatReq.wire = line;
        if (!client->boundRoomId.empty()) {
            seatReq.roomId = client->boundRoomId;
        } else if (client->matchId >= 0) {
            seatReq.roomId = std::to_string(client->matchId);
        }
        const RoomCommandResult seated = seatRelay_->sendSeatCommand(seatReq);
        if (!seated.errorReason.empty()) {
            sendJson(hdl, protocol::serializeErrorJson(seated.errorReason));
            return;
        }
        sendAll(seated.messages);
    } catch (const std::exception& ex) {
        std::ostringstream oss;
        oss << "player=" << player << " state=" << clientStateLabel(state)
            << " matchId=" << matchId << " command=\"" << truncateCommand(line)
            << "\" what=" << ex.what();
        logger_.log(LogLevel::Error, "Message", oss.str(), std::cerr);
        if (registry_.getClient(hdl) != nullptr) {
            sendJson(hdl, protocol::serializeRecoverableInternalErrorJson(
                              wasSeated, matchId));
        }
    } catch (...) {
        std::ostringstream oss;
        oss << "player=" << player << " state=" << clientStateLabel(state)
            << " matchId=" << matchId << " command=\"" << truncateCommand(line)
            << "\" what=unknown exception";
        logger_.log(LogLevel::Error, "Message", oss.str(), std::cerr);
        if (registry_.getClient(hdl) != nullptr) {
            sendJson(hdl, protocol::serializeRecoverableInternalErrorJson(
                              wasSeated, matchId));
        }
    }
}

void WebSocketServer::scheduleTick() {
    if (!tickTimer_) {
        return;
    }
    tickTimer_->expires_after(std::chrono::milliseconds(tickMs_));
    tickTimer_->async_wait([this](const asio::error_code& ec) { onTick(ec); });
}

void WebSocketServer::onTick(const asio::error_code& ec) {
    if (ec || !running_) {
        return;
    }

    // Before the Edge early return: every role reports its own traffic.
    trafficReporter_->maybeReport(std::chrono::steady_clock::now());

    if (role_ == ServerRole::Edge) {
        // Edge has no matchmaking expire / game tick — Auth owns those.
        scheduleTick();
        return;
    }

    const auto expired =
        matchCoordinator_.expire(std::chrono::steady_clock::now());
    for (const MatchExpireEvent& event : expired) {
        if (role_ == ServerRole::Auth && authControlBridge_) {
            authControlBridge_->publishMatchNotFound(event.userId);
            continue;
        }
        const auto hdl = registry_.hdlForUserId(event.userId);
        if (!hdl.has_value()) {
            continue;
        }
        const ClientConn* client = registry_.getClient(*hdl);
        if (client != nullptr) {
            logger_.log(LogLevel::Warn, "Matchmaking",
                        "Matchmaking timeout for " + client->username);
        }
        sendJson(*hdl, protocol::serializeErrorJson("match_not_found"));
    }

    // The timer fires later than tickMs_, so games advance by the real time.
    const int elapsedMs =
        tickClock_.elapsedMs(std::chrono::steady_clock::now());
    if (role_ == ServerRole::Auth && publisher_) {
        for (const RoomMessageBatch& batch :
             roomManager_.tickAllGrouped(elapsedMs)) {
            // Once per room: every Edge subscribes to this channel.
            publishRoomUpdates(*publisher_, batch.roomId, batch.messages);
            sendAll(batch.messages);
        }
    } else {
        sendAll(roomManager_.tickAll(elapsedMs));
    }
    scheduleTick();
}

int WebSocketServer::run() {
    try {
        server_.listen(port_);
        server_.start_accept();

        tickTimer_ = std::make_unique<asio::steady_timer>(server_.get_io_service());
        running_ = true;
        scheduleTick();

        auto postToIo = [this](std::function<void()> fn) {
            server_.get_io_service().post(std::move(fn));
        };

        if (role_ == ServerRole::Auth && redis_) {
            authSeatBridge_ = std::make_unique<AuthSeatCommandBridge>(
                *publisher_, redisUrl(), roomManager_, postToIo, &logger_);
            authSeatBridge_->start();
            authControlBridge_ = std::make_unique<AuthControlBridge>(
                *publisher_, redisUrl(), *routingStore_, matchCoordinator_,
                roomManager_, authContainerId_, postToIo, &logger_);
            authControlBridge_->start();
        }
        if (role_ == ServerRole::Edge && redis_) {
            edgeUpdateBridge_ = std::make_unique<EdgeRoomUpdateBridge>(
                redisUrl(), postToIo,
                [this](const std::vector<OutboundMessage>& messages) {
                    sendAll(messages);
                },
                &logger_);
            edgeUpdateBridge_->start();
            edgeInboxBridge_ = std::make_unique<EdgeInboxBridge>(
                redisUrl(), registry_, containerId_, postToIo,
                [this](std::int64_t userId, const std::string& payload) {
                    const auto hdl = registry_.hdlForUserId(userId);
                    if (hdl.has_value()) {
                        sendJson(*hdl, payload);
                    }
                },
                &logger_);
            edgeInboxBridge_->start();
        }

        {
            std::ostringstream oss;
            oss << "Kung Fu Chess WebSocket server listening on port " << port_
                << " SERVER_ROLE=" << toString(role_)
                << " CONTAINER_ID=" << containerId_;
            if (role_ == ServerRole::Edge) {
                oss << " AUTH_CONTAINER_ID=" << authContainerId_;
            }
            logger_.log(LogLevel::Info, "Server", oss.str());
        }
        if (role_ == ServerRole::Edge) {
            logger_.log(LogLevel::Info, "Server",
                        "Edge: control via auth inbox; seated via room Pub/Sub");
        } else if (role_ == ServerRole::Auth) {
            logger_.log(LogLevel::Info, "Server",
                        "Auth: control inbox + room command/updates Pub/Sub");
        }
        logger_.log(LogLevel::Info, "Server",
                    "Flow: AUTH <user> <pass> then PLAY or CREATE_ROOM / JOIN_ROOM");
        {
            std::ostringstream oss;
            oss << "Matchmaking: ELO +/-" << InMemoryMatchmakingQueue::eloWindow()
                << ", timeout "
                << (InMemoryMatchmakingQueue::queueTimeoutMs() / 1000) << "s";
            logger_.log(LogLevel::Info, "Server", oss.str());
        }
        logger_.log(LogLevel::Info, "Server",
                    "Rooms: CREATE_ROOM [code] | JOIN_ROOM <code> | LEAVE_ROOM");
        logger_.log(LogLevel::Info, "Server",
                    "Commands after match: WMe2e4 | WJe2 | WAIT 100 | STATE");

        server_.run();
        running_ = false;
        return 0;
    } catch (const std::exception& ex) {
        logger_.log(LogLevel::Error, "Server",
                    std::string("Server failed: ") + ex.what(), std::cerr);
        running_ = false;
        return 1;
    }
}
