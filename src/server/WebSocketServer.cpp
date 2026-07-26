#include "server/WebSocketServer.h"

#include "protocol/StateSerializer.h"
#include "server/MatchQueue.h"

#include <chrono>
#include <iostream>

WebSocketServer::WebSocketServer(const std::string& dbPath)
    : usersRepo_(dbPath),
      users_(usersRepo_),
      auth_(users_),
      registry_(),
      matchCoordinator_(registry_),
      roomManager_(registry_, users_, std::cout, "assets/sounds", std::cout) {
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
    roomManager_.clear();
}

void WebSocketServer::sendJson(ConnectionHdl hdl, const std::string& payload) {
    websocketpp::lib::error_code ec;
    server_.send(hdl, payload, websocketpp::frame::opcode::text, ec);
    if (ec) {
        std::cerr << "send failed: " << ec.message() << '\n';
    }
}

void WebSocketServer::sendAll(const std::vector<OutboundMessage>& messages) {
    for (const OutboundMessage& message : messages) {
        sendJson(message.hdl, message.payload);
    }
}

void WebSocketServer::onOpen(ConnectionHdl hdl) {
    // Accept all connections. Players AUTH then PLAY or CREATE/JOIN_ROOM.
    // Live-code JOIN seats Viewer spectators. Do not reject with server_full.
    registry_.registerConnection(hdl);
    sendJson(hdl, protocol::serializeAuthRequiredJson());
    std::cout << "Client connected — AUTH required (" << registry_.size()
              << " connected)\n";
}

void WebSocketServer::onClose(ConnectionHdl hdl) {
    const ClientConn* clientPtr = registry_.getClient(hdl);
    if (clientPtr == nullptr) {
        return;
    }
    const ClientConn client = *clientPtr;

    matchCoordinator_.removeFromQueue(client.playerId);

    if (client.state == ClientState::WaitingInRoom) {
        roomManager_.cancelWaitingRoom(hdl);
        std::cout << "Player " << client.username
                  << " disconnected while waiting in room — cancelled\n";
    } else if (client.state == ClientState::Seated && client.matchId >= 0) {
        const SoftDisconnectOutcome soft = roomManager_.markSeatDisconnected(
            client.matchId, hdl, std::chrono::steady_clock::now());
        sendAll(soft.messages);
        if (soft.kind == SoftDisconnectOutcome::Kind::SoftMarked) {
            std::cout << "Player " << client.username
                      << " soft-disconnected from match " << client.matchId
                      << " (20s reconnect window)\n";
        } else if (soft.kind == SoftDisconnectOutcome::Kind::DoubleDisconnect) {
            std::cout << "Match " << client.matchId
                      << " torn down (both players disconnected)\n";
        } else if (soft.kind == SoftDisconnectOutcome::Kind::AlreadyOver) {
            std::cout << "Player " << client.username
                      << " disconnected after game over (match "
                      << client.matchId << ")\n";
        }
    } else if (client.state == ClientState::Viewer && client.matchId >= 0) {
        roomManager_.removeSpectator(client.matchId, hdl);
        std::cout << "Viewer " << client.username
                  << " left match " << client.matchId << '\n';
    }

    registry_.removeConnection(hdl);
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
            roomManager_.tryRebind(auth.username, hdl, auth.rating);
        if (rebind.ok) {
            sendAll(rebind.messages);
            std::cout << "Player " << auth.username << " rebound to match "
                      << rebind.matchId << " as " << rebind.color << '\n';
            return;
        }

        if (registry_.usernameAlreadyConnected(auth.username)) {
            sendJson(hdl, protocol::serializeErrorJson("already_logged_in"));
            return;
        }

        // Always Authenticated after AUTH so CREATE_ROOM / JOIN_ROOM / PLAY can
        // return real room/matchmaking errors. Spectators join later via
        // JOIN_ROOM on a live code (Viewer + MatchRoom spectator list).
        registry_.setAuthenticated(hdl, auth.username, auth.rating);
        sendJson(hdl, protocol::serializeAuthOkJson(auth.username, auth.rating,
                                                    "player"));
        std::cout << "Player " << auth.username << " authenticated (rating "
                  << auth.rating << ")\n";
    } catch (const std::exception& ex) {
        std::cerr << "AUTH failed: " << ex.what() << '\n';
        sendJson(hdl, protocol::serializeErrorJson("runtime_error"));
    }
}

void WebSocketServer::onMessage(ConnectionHdl hdl, WsServer::message_ptr msg) {
    const std::string line = msg->get_payload();
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr) {
        return;
    }

    if (client->state == ClientState::PendingAuth) {
        handleAuth(hdl, line);
        return;
    }

    if (client->state == ClientState::Viewer) {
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
                std::cout << "Player " << after->username
                          << " entered queue (rating " << after->rating << ")\n";
            }
            if (play.kind == MatchPlayResult::Kind::Searching) {
                sendJson(hdl, protocol::serializeSearchingJson());
                return;
            }
            sendAll(roomManager_.createMatch(play.white, play.black));
            return;
        }
        sendJson(hdl, protocol::serializeErrorJson("not_seated"));
        return;
    }

    if (client->state != ClientState::Seated) {
        sendJson(hdl, protocol::serializeErrorJson("not_seated"));
        return;
    }

    const RoomCommandResult seated = roomManager_.handleSeatedCommand(hdl, line);
    if (!seated.errorReason.empty()) {
        sendJson(hdl, protocol::serializeErrorJson(seated.errorReason));
        return;
    }
    sendAll(seated.messages);
}

void WebSocketServer::scheduleTick() {
    if (!tickTimer_) {
        return;
    }
    tickTimer_->expires_after(std::chrono::milliseconds(kTickMs));
    tickTimer_->async_wait([this](const asio::error_code& ec) { onTick(ec); });
}

void WebSocketServer::onTick(const asio::error_code& ec) {
    if (ec || !running_) {
        return;
    }

    const auto expired =
        matchCoordinator_.expire(std::chrono::steady_clock::now());
    for (const MatchExpireEvent& event : expired) {
        const ClientConn* client = registry_.getClient(event.hdl);
        if (client != nullptr) {
            std::cout << "Matchmaking timeout for " << client->username << '\n';
        }
        sendJson(event.hdl, protocol::serializeErrorJson("match_not_found"));
    }

    sendAll(roomManager_.tickAll(kTickMs));
    scheduleTick();
}

int WebSocketServer::run() {
    try {
        server_.listen(kPort);
        server_.start_accept();

        tickTimer_ = std::make_unique<asio::steady_timer>(server_.get_io_service());
        running_ = true;
        scheduleTick();

        std::cout << "Kung Fu Chess WebSocket server listening on port " << kPort
                  << '\n';
        std::cout << "Flow: AUTH <user> <pass> then PLAY or CREATE_ROOM / JOIN_ROOM\n";
        std::cout << "Matchmaking: ELO +/-" << MatchQueue::kEloWindow
                  << ", timeout " << (MatchQueue::kQueueTimeoutMs / 1000)
                  << "s\n";
        std::cout << "Rooms: CREATE_ROOM [code] | JOIN_ROOM <code> | LEAVE_ROOM\n";
        std::cout << "Commands after match: WMe2e4 | WJe2 | WAIT 100 | STATE\n";

        server_.run();
        running_ = false;
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Server failed: " << ex.what() << '\n';
        running_ = false;
        return 1;
    }
}
