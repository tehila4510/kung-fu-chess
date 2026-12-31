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
#include "server/ClientMessageRouter.h"
#include "server/ClientNotifier.h"
#include "server/ConnectionRegistry.h"
#include "server/ILobbyActions.h"
#include "server/MatchCoordinator.h"
#include "server/RoomManager.h"
#include "server/IRoomCommandRelay.h"
#include "server/AuthSeatCommandBridge.h"
#include "server/AuthControlBridge.h"
#include "server/CountingPublisher.h"
#include "server/IClientTransport.h"
#include "server/TrafficReporter.h"
#include "server/TrafficStats.h"
#include "server/WebSocketppTransport.h"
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

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

struct WebSocketServerTestPeer;

class WebSocketServer {
    friend struct WebSocketServerTestPeer;

    std::uint16_t port_;
    int tickMs_;
    ServerRole role_;
    Logger logger_;
    WsServer server_;
    TrafficStats traffic_;
    std::unique_ptr<TrafficReporter> trafficReporter_;
    std::unique_ptr<IClientTransport> clientTransport_;
    std::unique_ptr<IUserRepository> usersRepo_;
    UserService users_;
    AuthController auth_;
    ConnectionRegistry registry_;
    // Built in the constructor, once clientTransport_ exists.
    std::unique_ptr<ClientNotifier> notifier_;
    std::unique_ptr<RedisClient> redis_;
    std::unique_ptr<IMessagePublisher> injectedPublisher_;
    // Counting wrapper over injectedPublisher_ or redis_; null without either.
    std::unique_ptr<CountingPublisher> publisher_;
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
    std::unique_ptr<ILobbyActions> lobby_;
    std::unique_ptr<ClientMessageRouter> router_;
    std::unique_ptr<AuthSeatCommandBridge> authSeatBridge_;
    std::unique_ptr<AuthControlBridge> authControlBridge_;
    std::unique_ptr<EdgeRoomUpdateBridge> edgeUpdateBridge_;
    std::unique_ptr<EdgeInboxBridge> edgeInboxBridge_;

    std::unique_ptr<asio::steady_timer> tickTimer_;
    bool running_ = false;

    bool publishControl(const AuthInboxEnvelope& envelope);
    // Picks the local or relayed implementations that match role_.
    void buildRoleStrategies();

    void onOpen(ConnectionHdl hdl);
    void onClose(ConnectionHdl hdl);
    void onMessage(ConnectionHdl hdl, WsServer::message_ptr msg);
    void handleAuth(ConnectionHdl hdl, const std::string& line);
    void scheduleTick();
    void onTick(const asio::error_code& ec);

public:
    // usersRepo nullptr → PostgresUserRepository.
    // routingStore nullptr → RedisRoutingStore (production) or InMemory under
    // KUNGFU_SERVER_TEST.
    // transport nullptr → WebSocketppTransport. Sends are always counted.
    // publisher nullptr → the Redis client. Publishes are always counted.
    // Requires SESSION_TICKET_SECRET. Production also requires reachable REDIS_URL.
    explicit WebSocketServer(
        std::unique_ptr<IUserRepository> usersRepo = nullptr,
        std::unique_ptr<IRoutingStore> routingStore = nullptr,
        std::unique_ptr<IClientTransport> transport = nullptr,
        std::unique_ptr<IMessagePublisher> publisher = nullptr);
    ~WebSocketServer();
    int run();
};

#endif
