#ifndef REDIS_CLIENT_H
#define REDIS_CLIENT_H

#include "server/redis/IMessagePublisher.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct RedisEndpoint {
    std::string host = "127.0.0.1";
    int port = 6379;
};

// Host+port from REDIS_URL-style URI (shared by RedisClient / RedisSubscriber).
RedisEndpoint parseRedisEndpoint(const std::string& url);

// Thin synchronous hiredis wrapper. Connects from REDIS_URL-style URI.
// Pub/Sub SUBSCRIBE must use RedisSubscriber (dedicated connection).
class RedisClient : public IMessagePublisher {
    mutable void* ctx_ = nullptr;  // redisContext*

    void* command(const char* format, ...);
    void throwIfBad(void* reply, const char* what) const;

public:
    // url examples: redis://127.0.0.1:6379  redis://localhost:6379/0
    explicit RedisClient(const std::string& url);
    ~RedisClient();

    RedisClient(const RedisClient&) = delete;
    RedisClient& operator=(const RedisClient&) = delete;

    void set(const std::string& key, const std::string& value);
    // SET key value NX EX ttlSeconds. Returns true if the key was set.
    bool setNxEx(const std::string& key, const std::string& value,
                 int ttlSeconds);
    std::optional<std::string> get(const std::string& key) const;
    void del(const std::string& key);
    void sadd(const std::string& key, const std::string& member);
    void srem(const std::string& key, const std::string& member);
    std::vector<std::string> smembers(const std::string& key) const;
    void zadd(const std::string& key, double score, const std::string& member);
    void zrem(const std::string& key, const std::string& member);
    std::vector<std::string> zrangeByScore(const std::string& key, double min,
                                           double max) const;
    std::vector<std::string> zrangeAll(const std::string& key) const;
    std::optional<double> zscore(const std::string& key,
                                 const std::string& member) const;
    std::size_t zcard(const std::string& key) const;
    // PUBLISH channel message. Returns receiver count from Redis.
    std::int64_t publish(const std::string& channel,
                         const std::string& message) override;
    // PING; throws on failure.
    void ping() const;
};

#endif
