#ifndef I_ROUTING_STORE_H
#define I_ROUTING_STORE_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Routing + container registry port (Redis in prod, in-memory in tests).
// Key naming is fixed for Step 6 TTL/heartbeat to stay additive.
class IRoutingStore {
public:
    virtual ~IRoutingStore() = default;

    virtual void setUserEdge(std::int64_t userId,
                             const std::string& edgeContainerId) = 0;
    virtual std::optional<std::string> getUserEdge(std::int64_t userId) const = 0;
    virtual void clearUserEdge(std::int64_t userId) = 0;

    virtual void setRoomAuthoritative(const std::string& roomId,
                                      const std::string& authContainerId) = 0;
    virtual std::optional<std::string> getRoomAuthoritative(
        const std::string& roomId) const = 0;
    virtual void clearRoomAuthoritative(const std::string& roomId) = 0;

    virtual void registerContainer(const std::string& containerId) = 0;
    virtual void unregisterContainer(const std::string& containerId) = 0;
    virtual std::vector<std::string> listAuthoritativeContainers() const = 0;
};

#endif
