#ifndef REDIS_ROUTING_STORE_H
#define REDIS_ROUTING_STORE_H

#include "server/redis/IRoutingStore.h"
#include "server/redis/RedisClient.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Redis key schema (no TTL in Step 2):
//   route:user:{userId}:edge
//   route:room:{roomId}:auth
//   alloc:containers
class RedisRoutingStore : public IRoutingStore {
    RedisClient& redis_;

    static std::string userEdgeKey(std::int64_t userId);
    static std::string roomAuthKey(const std::string& roomId);

public:
    static constexpr const char* kContainersKey = "alloc:containers";

    explicit RedisRoutingStore(RedisClient& redis);
    ~RedisRoutingStore() override = default;

    RedisRoutingStore(const RedisRoutingStore&) = delete;
    RedisRoutingStore& operator=(const RedisRoutingStore&) = delete;

    void setUserEdge(std::int64_t userId,
                     const std::string& edgeContainerId) override;
    std::optional<std::string> getUserEdge(std::int64_t userId) const override;
    void clearUserEdge(std::int64_t userId) override;

    void setRoomAuthoritative(const std::string& roomId,
                              const std::string& authContainerId) override;
    std::optional<std::string> getRoomAuthoritative(
        const std::string& roomId) const override;
    void clearRoomAuthoritative(const std::string& roomId) override;

    void registerContainer(const std::string& containerId) override;
    void unregisterContainer(const std::string& containerId) override;
    std::vector<std::string> listAuthoritativeContainers() const override;
};

#endif
