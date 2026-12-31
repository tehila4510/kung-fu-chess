#ifndef CLIENT_NOTIFIER_H
#define CLIENT_NOTIFIER_H

#include "server/ConnectionRegistry.h"
#include "server/IClientTransport.h"
#include "server/OutboundMessage.h"

#include <cstdint>
#include <string>
#include <vector>

// Delivers JSON to clients connected to this process.
class ClientNotifier {
    const ConnectionRegistry& registry_;
    IClientTransport& transport_;

public:
    ClientNotifier(const ConnectionRegistry& registry,
                   IClientTransport& transport);

    void send(ConnectionHdl hdl, const std::string& payload);
    // Users without a connection here are skipped.
    void sendToUser(std::int64_t userId, const std::string& payload);
    void sendAll(const std::vector<OutboundMessage>& messages);
};

#endif
