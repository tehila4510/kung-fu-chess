#ifndef COUNTING_CLIENT_TRANSPORT_H
#define COUNTING_CLIENT_TRANSPORT_H

#include "server/IClientTransport.h"
#include "server/TrafficStats.h"

#include <memory>

// Decorator: forwards to the inner transport and records successful sends.
class CountingClientTransport : public IClientTransport {
    std::unique_ptr<IClientTransport> inner_;
    TrafficStats& stats_;

public:
    CountingClientTransport(std::unique_ptr<IClientTransport> inner,
                            TrafficStats& stats);
    bool send(ConnectionHdl hdl, const std::string& payload) override;
};

#endif
