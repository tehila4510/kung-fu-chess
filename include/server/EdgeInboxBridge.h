#ifndef EDGE_INBOX_BRIDGE_H
#define EDGE_INBOX_BRIDGE_H

#include "server/ConnectionRegistry.h"
#include "server/redis/ControlPubSubEnvelopes.h"
#include "server/redis/RedisClient.h"
#include "server/redis/RedisSubscriber.h"

#include <functional>
#include <string>
#include <thread>

class Logger;

// Edge: SUBSCRIBE edge:{containerId}:inbox; apply directives + deliver JSON.
class EdgeInboxBridge {
public:
    using PostFn = std::function<void(std::function<void()>)>;
    using SendFn =
        std::function<void(std::int64_t userId, const std::string& payload)>;

private:
    RedisSubscriber subscriber_;
    ConnectionRegistry& registry_;
    std::string edgeContainerId_;
    PostFn post_;
    SendFn send_;
    Logger* logger_ = nullptr;
    std::thread thread_;
    bool started_ = false;

    void onRawMessage(const std::string& channel, const std::string& payload);
    void handleEnvelope(const EdgeInboxEnvelope& envelope);
    void applyDirective(const EdgeClientDirective& directive);

public:
    EdgeInboxBridge(const std::string& redisUrl, ConnectionRegistry& registry,
                    std::string edgeContainerId, PostFn post, SendFn send,
                    Logger* logger = nullptr);
    ~EdgeInboxBridge();

    EdgeInboxBridge(const EdgeInboxBridge&) = delete;
    EdgeInboxBridge& operator=(const EdgeInboxBridge&) = delete;

    void start();
    void stop();
};

// Edge helper: PUBLISH to auth:{id}:inbox.
bool publishAuthInbox(IMessagePublisher& publisher, const std::string& authContainerId,
                      const AuthInboxEnvelope& envelope);

#endif
