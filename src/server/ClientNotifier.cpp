#include "server/ClientNotifier.h"

ClientNotifier::ClientNotifier(const ConnectionRegistry& registry,
                               IClientTransport& transport)
    : registry_(registry), transport_(transport) {}

void ClientNotifier::send(ConnectionHdl hdl, const std::string& payload) {
    transport_.send(hdl, payload);
}

void ClientNotifier::sendToUser(std::int64_t userId,
                                const std::string& payload) {
    if (userId <= 0) {
        return;
    }
    const auto hdl = registry_.hdlForUserId(userId);
    if (hdl.has_value()) {
        send(*hdl, payload);
    }
}

void ClientNotifier::sendAll(const std::vector<OutboundMessage>& messages) {
    for (const OutboundMessage& message : messages) {
        sendToUser(message.userId, message.payload);
    }
}
