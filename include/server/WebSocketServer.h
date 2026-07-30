#ifndef WEB_SOCKET_SERVER_H
#define WEB_SOCKET_SERVER_H

#ifndef ASIO_STANDALONE
#define ASIO_STANDALONE
#endif
#ifndef _WEBSOCKETPP_CPP11_STL_
#define _WEBSOCKETPP_CPP11_STL_
#endif
// MinGW skips auto C++11 threads in websocketpp; force std::thread (no Boost).
#ifndef _WEBSOCKETPP_CPP11_THREAD_
#define _WEBSOCKETPP_CPP11_THREAD_
#endif

#include "auth/AuthController.h"
#include "auth/IUserRepository.h"
#include "auth/UserService.h"
#include "server/ConnectionRegistry.h"
#include "server/MatchCoordinator.h"
#include "server/RoomManager.h"
#include "server/redis/InMemorySessionTicketStore.h"
#include "server/redis/SessionTicketService.h"
#include "util/Logger.h"

#include <asio.hpp>
#include <websocketpp/config/asio_no_tls.hpp>
#include <websocketpp/server.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using WsServer = websocketpp::server<websocketpp::config::asio>;

// Test-only peer: invoke private handlers without a live websocketpp accept loop.
struct WebSocketServerTestPeer;

class WebSocketServer {
    friend struct WebSocketServerTestPeer;

    // Declared before users_/roomManager_ so Logger outlives dependents.
    std::uint16_t port_;
    int tickMs_;
    Logger logger_;
    WsServer server_;
    std::unique_ptr<IUserRepository> usersRepo_;
    UserService users_;
    AuthController auth_;
    ConnectionRegistry registry_;
    MatchCoordinator matchCoordinator_;
    InMemorySessionTicketStore ticketStore_;
    SessionTicketService tickets_;
    RoomManager roomManager_;

    std::unique_ptr<asio::steady_timer> tickTimer_;
    bool running_ = false;

    void onOpen(ConnectionHdl hdl);
    void onClose(ConnectionHdl hdl);
    void onMessage(ConnectionHdl hdl, WsServer::message_ptr msg);
    void handleAuth(ConnectionHdl hdl, const std::string& line);
    void handleBindRoom(ConnectionHdl hdl, const std::string& line);
    void scheduleTick();
    void onTick(const asio::error_code& ec);
    void sendJson(ConnectionHdl hdl, const std::string& payload);
    void sendAll(const std::vector<OutboundMessage>& messages);

public:
    // nullptr → PostgresUserRepository from USERS_DATABASE_URL.
    // Requires SESSION_TICKET_SECRET in the environment (no insecure default).
    // Call loadDotEnv first for production.
    explicit WebSocketServer(std::unique_ptr<IUserRepository> usersRepo = nullptr);
    ~WebSocketServer();
    int run();
};

#endif
