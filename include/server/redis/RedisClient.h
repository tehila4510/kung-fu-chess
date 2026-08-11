#ifndef REDIS_CLIENT_H
#define REDIS_CLIENT_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Thin synchronous hiredis wrapper. Connects from REDIS_URL-style URI.
class RedisClient {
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
    std::optional<std::string> get(const std::string& key) const;
    void del(const std::string& key);
    void sadd(const std::string& key, const std::string& member);
    void srem(const std::string& key, const std::string& member);
    std::vector<std::string> smembers(const std::string& key) const;
    // PING; throws on failure.
    void ping() const;
};

#endif
