#ifndef AUTH_SEAT_COMMAND_BRIDGE_H
#define AUTH_SEAT_COMMAND_BRIDGE_H

#include "server/RoomManager.h"
#include "server/redis/RedisClient.h"
#include "server/redis/RedisSubscriber.h"

#include <functional>
#include <string>
#include <thread>
#include <vector>

class Logger;

// Authoritative: PSUBSCRIBE room:* (commands), handle on io strand, PUBLISH updates.
class AuthSeatCommandBridge {
public:
    using PostFn = std::function<void(std::function<void()>)>;

private:
    IMessagePublisher& publisher_;
    RedisSubscriber subscriber_;
    RoomManager& rooms_;
    PostFn post_;
    Logger* logger_ = nullptr;
    std::thread thread_;
    bool started_ = false;

    void onRawMessage(const std::string& channel, const std::string& payload);
    void handleSeatCommand(const std::string& channel,
                           const std::string& payload);

public:
    AuthSeatCommandBridge(IMessagePublisher& publisher, const std::string& redisUrl,
                          RoomManager& rooms, PostFn post,
                          Logger* logger = nullptr);
    ~AuthSeatCommandBridge();

    AuthSeatCommandBridge(const AuthSeatCommandBridge&) = delete;
    AuthSeatCommandBridge& operator=(const AuthSeatCommandBridge&) = delete;

    void start();
    void stop();

    void publishRoomUpdates(const std::string& roomId,
                            const std::vector<OutboundMessage>& messages);
};

#endif
