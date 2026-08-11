#ifndef EDGE_ROOM_UPDATE_BRIDGE_H
#define EDGE_ROOM_UPDATE_BRIDGE_H

#include "server/RoomManager.h"
#include "server/redis/RedisSubscriber.h"

#include <functional>
#include <string>
#include <thread>
#include <vector>

class Logger;

// Edge: PSUBSCRIBE room:*:updates at boot; deliver payloads for local userIds.
class EdgeRoomUpdateBridge {
public:
    using PostFn = std::function<void(std::function<void()>)>;
    using DeliverFn =
        std::function<void(const std::vector<OutboundMessage>& messages)>;

private:
    RedisSubscriber subscriber_;
    PostFn post_;
    DeliverFn deliver_;
    Logger* logger_ = nullptr;
    std::thread thread_;
    bool started_ = false;

    void onRawMessage(const std::string& channel, const std::string& payload);
    void handleUpdates(const std::string& channel, const std::string& payload);

public:
    EdgeRoomUpdateBridge(const std::string& redisUrl, PostFn post,
                         DeliverFn deliver, Logger* logger = nullptr);
    ~EdgeRoomUpdateBridge();

    EdgeRoomUpdateBridge(const EdgeRoomUpdateBridge&) = delete;
    EdgeRoomUpdateBridge& operator=(const EdgeRoomUpdateBridge&) = delete;

    void start();
    void stop();
};

#endif
