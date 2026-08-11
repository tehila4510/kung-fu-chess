#include "server/redis/RedisSessionTicketStore.h"

RedisSessionTicketStore::RedisSessionTicketStore(RedisClient& redis)
    : redis_(redis) {}

bool RedisSessionTicketStore::tryMarkUsed(const std::string& nonce,
                                          int ttlSeconds) {
    if (nonce.empty() || ttlSeconds <= 0) {
        return false;
    }
    const std::string key = "ticket:used:" + nonce;
    return redis_.setNxEx(key, "1", ttlSeconds);
}
