#ifndef AUTH_CONTROL_BRIDGE_H
#define AUTH_CONTROL_BRIDGE_H

#include "server/MatchCoordinator.h"
#include "server/RoomManager.h"
#include "server/redis/ControlPubSubEnvelopes.h"
#include "server/redis/IRoutingStore.h"
#include "server/redis/RedisClient.h"
#include "server/redis/RedisSubscriber.h"

#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

class Logger;

struct QueuedPlayerProfile {
    std::string username;
    int rating = 0;
};

// Authoritative control inbox: SUBSCRIBE auth:{id}:inbox.
class AuthControlBridge {
public:
    using PostFn = std::function<void(std::function<void()>)>;

private:
    IMessagePublisher& publisher_;
    RedisSubscriber subscriber_;
    IRoutingStore& routing_;
    MatchCoordinator& matchCoordinator_;
    RoomManager& rooms_;
    std::string authContainerId_;
    PostFn post_;
    Logger* logger_ = nullptr;
    std::thread thread_;
    bool started_ = false;
    std::unordered_map<std::int64_t, QueuedPlayerProfile> playProfiles_;

    void onRawMessage(const std::string& channel, const std::string& payload);
    void handleEnvelope(const AuthInboxEnvelope& envelope);
    void publishToUserEdge(std::int64_t userId, EdgeClientDirective directive);
    void publishMessagesGrouped(
        const std::vector<OutboundMessage>& messages,
        const std::unordered_map<std::int64_t, EdgeClientDirective>& stateByUser);
    void rememberPlayProfile(const AuthInboxEnvelope& envelope);
    SeatPlayerInfo profileOrUnknown(std::int64_t userId) const;
    void handlePlay(const AuthInboxEnvelope& envelope);
    void handleCreateRoom(const AuthInboxEnvelope& envelope);
    void handleJoinRoom(const AuthInboxEnvelope& envelope);
    void handleLeaveRoom(const AuthInboxEnvelope& envelope);
    void handleDisconnect(const AuthInboxEnvelope& envelope);
    void handleRebind(const AuthInboxEnvelope& envelope);
    void handleResign(const AuthInboxEnvelope& envelope);
    void deliverRoomCommand(const RoomCommandResult& result,
                            std::int64_t actorUserId,
                            const EdgeClientDirective& actorState);

public:
    AuthControlBridge(IMessagePublisher& publisher, const std::string& redisUrl,
                      IRoutingStore& routing, MatchCoordinator& matchCoordinator,
                      RoomManager& rooms, std::string authContainerId,
                      PostFn post, Logger* logger = nullptr);
    ~AuthControlBridge();

    AuthControlBridge(const AuthControlBridge&) = delete;
    AuthControlBridge& operator=(const AuthControlBridge&) = delete;

    void start();
    void stop();

    void publishMatchNotFound(std::int64_t userId);
    // Soft-disconnect / resign opponent payloads via room updates when possible.
    void publishRoomUpdates(const std::string& roomId,
                            const std::vector<OutboundMessage>& messages);
};

#endif
