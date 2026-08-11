#ifndef REDIS_SUBSCRIBER_H
#define REDIS_SUBSCRIBER_H

#include <atomic>
#include <functional>
#include <string>

class RedisSubscriber {
    void* ctx_ = nullptr;  // redisContext*
    std::atomic<bool> stop_{false};

    void throwIfBad(void* reply, const char* what) const;
    void applySocketTimeoutMs(int timeoutMs);

public:
    using MessageHandler =
        std::function<void(const std::string& channel, const std::string& payload)>;

    explicit RedisSubscriber(const std::string& url);
    ~RedisSubscriber();

    RedisSubscriber(const RedisSubscriber&) = delete;
    RedisSubscriber& operator=(const RedisSubscriber&) = delete;

    void subscribe(const std::string& channel);
    void unsubscribe(const std::string& channel);
    void psubscribe(const std::string& pattern);

    // Blocking: deliver messages until requestStop() (polls with short socket timeout).
    // Handles both SUBSCRIBE "message" and PSUBSCRIBE "pmessage" replies.
    void run(MessageHandler handler);

    void requestStop();
};

#endif
