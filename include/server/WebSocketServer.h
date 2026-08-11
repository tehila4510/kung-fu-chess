#ifndef WEB_SOCKET_SERVER_H
#define WEB_SOCKET_SERVER_H

#ifndef ASIO_STANDALONE
#define ASIO_STANDALONE
#endif
#ifndef _WEBSOCKETPP_CPP11_STL_
#define _WEBSOCKETPP_CPP11_STL_
#endif
#ifndef _WEBSOCKETPP_CPP11_THREAD_
#define _WEBSOCKETPP_CPP11_THREAD_
#endif

#include "auth/AuthController.h"
#include "auth/IUserRepository.h"
#include "auth/UserService.h"
#include "server/ConnectionRegistry.h"
#include "server/MatchCoordinator.h"
#include "server/RoomManager.h"
#include "server/IRoomCommandRelay.h"
#include "server/AuthSeatCommandBridge.h"
#include "server/AuthControlBridge.h"
#include "server/EdgeRoomUpdateBridge.h"
#include "server/EdgeInboxBridge.h"
#include "server/redis/ControlPubSubEnvelopes.h"
#include "server/redis/GameAllocator.h"
#include "server/redis/IMatchmakingQueue.h"
#include "server/redis/IRoutingStore.h"
#include "server/redis/ISessionTicketStore.h"
#include "server/redis/RedisClient.h"
#include "server/redis/SessionTicketService.h"
#include "util/Env.h"
#include "util/Logger.h"

#include <asio.hpp>
#include <websocketpp/config/asio_no_tls.hpp>
#include <websocketpp/server.hpp>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using WsServer = websocketpp::server<websocketpp::config::asio>;

struct WebSocketServerTestPeer;

class WebSocketServer {
    friend struct WebSocketServerTestPeer;

    std::uint16_t port_;
    int tickMs_;
    ServerRole role_;
    Logger logger_;
    WsServer server_;
    std::unique_ptr<IUserRepository> usersRepo_;
    UserService users_;
    AuthController auth_;
    ConnectionRegistry registry_;
    std::unique_ptr<RedisClient> redis_;
    std::unique_ptr<IRoutingStore> routingStore_;
    std::unique_ptr<ISessionTicketStore> ticketStore_;
    SessionTicketService tickets_;
    std::unique_ptr<IMatchmakingQueue> matchmakingQueue_;
    MatchCoordinator matchCoordinator_;
    GameAllocator allocator_;
    std::string containerId_;
    std::string authContainerId_;
    RoomManager roomManager_;
    std::unique_ptr<IRoomCommandRelay> seatRelay_;
    std::unique_ptr<AuthSeatCommandBridge> authSeatBridge_;
    std::unique_ptr<AuthControlBridge> authControlBridge_;
    std::unique_ptr<EdgeRoomUpdateBridge> edgeUpdateBridge_;
    std::unique_ptr<EdgeInboxBridge> edgeInboxBridge_;

    std::unique_ptr<asio::steady_timer> tickTimer_;
    bool running_ = false;

    bool publishControl(const AuthInboxEnvelope& envelope);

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
    // usersRepo nullptr → PostgresUserRepository.
    // routingStore nullptr → RedisRoutingStore (production) or InMemory under
    // KUNGFU_SERVER_TEST.
    // Requires SESSION_TICKET_SECRET. Production also requires reachable REDIS_URL.
    explicit WebSocketServer(
        std::unique_ptr<IUserRepository> usersRepo = nullptr,
        std::unique_ptr<IRoutingStore> routingStore = nullptr);
    ~WebSocketServer();
    int run();
};

#endif
