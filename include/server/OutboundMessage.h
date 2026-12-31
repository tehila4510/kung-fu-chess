#ifndef OUTBOUND_MESSAGE_H
#define OUTBOUND_MESSAGE_H

#include <cstdint>
#include <string>

// A JSON body addressed to a player, not yet tied to a connection.
struct OutboundMessage {
    // Monolith adapter (ClientNotifier::sendAll) maps userId → ConnectionHdl
    // via ConnectionRegistry. Edge/Auth relay will publish by userId/roomId.
    std::int64_t userId = 0;
    std::string payload;
};

#endif
