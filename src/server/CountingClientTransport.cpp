#include "server/CountingClientTransport.h"

#include <stdexcept>
#include <utility>

CountingClientTransport::CountingClientTransport(
    std::unique_ptr<IClientTransport> inner, TrafficStats& stats)
    : inner_(std::move(inner)), stats_(stats) {
    if (!inner_) {
        throw std::invalid_argument("CountingClientTransport: inner is null");
    }
}

bool CountingClientTransport::send(ConnectionHdl hdl,
                                   const std::string& payload) {
    const bool sent = inner_->send(hdl, payload);
    if (sent) {
        stats_.recordClientOut(payload);
    }
    return sent;
}
