#ifndef GAME_ALLOCATOR_H
#define GAME_ALLOCATOR_H

#include "server/redis/IGameAllocator.h"
#include "server/redis/IRoutingStore.h"

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>

// Round-robin over IRoutingStore::listAuthoritativeContainers().
class GameAllocator : public IGameAllocator {
    IRoutingStore& store_;
    mutable std::mutex mutex_;
    std::size_t cursor_ = 0;

public:
    explicit GameAllocator(IRoutingStore& store);
    ~GameAllocator() override = default;

    GameAllocator(const GameAllocator&) = delete;
    GameAllocator& operator=(const GameAllocator&) = delete;

    std::optional<std::string> allocate() override;
};

#endif
