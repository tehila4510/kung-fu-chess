#include "server/redis/InMemoryRoutingStore.h"

#include <algorithm>

void InMemoryRoutingStore::setUserEdge(std::int64_t userId,
                                       const std::string& edgeContainerId) {
    userEdge_[userId] = edgeContainerId;
}

std::optional<std::string> InMemoryRoutingStore::getUserEdge(
    std::int64_t userId) const {
    const auto it = userEdge_.find(userId);
    if (it == userEdge_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void InMemoryRoutingStore::clearUserEdge(std::int64_t userId) {
    userEdge_.erase(userId);
}

void InMemoryRoutingStore::setRoomAuthoritative(
    const std::string& roomId, const std::string& authContainerId) {
    roomAuth_[roomId] = authContainerId;
}

std::optional<std::string> InMemoryRoutingStore::getRoomAuthoritative(
    const std::string& roomId) const {
    const auto it = roomAuth_.find(roomId);
    if (it == roomAuth_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void InMemoryRoutingStore::clearRoomAuthoritative(const std::string& roomId) {
    roomAuth_.erase(roomId);
}

void InMemoryRoutingStore::registerContainer(const std::string& containerId) {
    if (!containerId.empty()) {
        containers_.insert(containerId);
    }
}

void InMemoryRoutingStore::unregisterContainer(const std::string& containerId) {
    containers_.erase(containerId);
}

std::vector<std::string> InMemoryRoutingStore::listAuthoritativeContainers()
    const {
    std::vector<std::string> out(containers_.begin(), containers_.end());
    std::sort(out.begin(), out.end());
    return out;
}
