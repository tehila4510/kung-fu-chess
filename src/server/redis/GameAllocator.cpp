#include "server/redis/GameAllocator.h"

GameAllocator::GameAllocator(IRoutingStore& store) : store_(store) {}

std::optional<std::string> GameAllocator::allocate() {
    const std::vector<std::string> containers =
        store_.listAuthoritativeContainers();
    if (containers.empty()) {
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t index = cursor_ % containers.size();
    ++cursor_;
    return containers[index];
}
