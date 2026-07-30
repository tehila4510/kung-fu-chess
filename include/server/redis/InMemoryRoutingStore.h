#ifndef IN_MEMORY_ROUTING_STORE_H
#define IN_MEMORY_ROUTING_STORE_H

#include "server/redis/IRoutingStore.h"

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class InMemoryRoutingStore : public IRoutingStore {
    std::unordered_map<std::int64_t, std::string> userEdge_;
    std::unordered_map<std::string, std::string> roomAuth_;
    std::unordered_set<std::string> containers_;

public:
    InMemoryRoutingStore() = default;
    ~InMemoryRoutingStore() override = default;

    InMemoryRoutingStore(const InMemoryRoutingStore&) = delete;
    InMemoryRoutingStore& operator=(const InMemoryRoutingStore&) = delete;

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
