#ifndef I_CLIENT_TRANSPORT_H
#define I_CLIENT_TRANSPORT_H

#include "server/ConnectionRegistry.h"

#include <string>

// Outbound port for messages to a connected client.
class IClientTransport {
public:
    virtual ~IClientTransport() = default;

    // Returns true when the message was accepted for sending.
    virtual bool send(ConnectionHdl hdl, const std::string& payload) = 0;
};

#endif
