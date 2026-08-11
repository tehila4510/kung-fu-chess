#include "server/redis/RedisRoutingStore.h"

#include <algorithm>
#include <sstream>

std::string RedisRoutingStore::userEdgeKey(std::int64_t userId) {
    std::ostringstream oss;
    oss << "route:user:" << userId << ":edge";
    return oss.str();
}

std::string RedisRoutingStore::roomAuthKey(const std::string& roomId) {
    return "route:room:" + roomId + ":auth";
}

RedisRoutingStore::RedisRoutingStore(RedisClient& redis) : redis_(redis) {}

void RedisRoutingStore::setUserEdge(std::int64_t userId,
                                    const std::string& edgeContainerId) {
    redis_.set(userEdgeKey(userId), edgeContainerId);
}

std::optional<std::string> RedisRoutingStore::getUserEdge(
    std::int64_t userId) const {
    return redis_.get(userEdgeKey(userId));
}

void RedisRoutingStore::clearUserEdge(std::int64_t userId) {
    redis_.del(userEdgeKey(userId));
}

void RedisRoutingStore::setRoomAuthoritative(
    const std::string& roomId, const std::string& authContainerId) {
    redis_.set(roomAuthKey(roomId), authContainerId);
}

std::optional<std::string> RedisRoutingStore::getRoomAuthoritative(
    const std::string& roomId) const {
    return redis_.get(roomAuthKey(roomId));
}

void RedisRoutingStore::clearRoomAuthoritative(const std::string& roomId) {
    redis_.del(roomAuthKey(roomId));
}

void RedisRoutingStore::registerContainer(const std::string& containerId) {
    if (!containerId.empty()) {
        redis_.sadd(kContainersKey, containerId);
    }
}

void RedisRoutingStore::unregisterContainer(const std::string& containerId) {
    if (!containerId.empty()) {
        redis_.srem(kContainersKey, containerId);
    }
}

std::vector<std::string> RedisRoutingStore::listAuthoritativeContainers()
    const {
    std::vector<std::string> out = redis_.smembers(kContainersKey);
    std::sort(out.begin(), out.end());
    return out;
}
