#ifndef COUNTING_PUBLISHER_H
#define COUNTING_PUBLISHER_H

#include "server/TrafficStats.h"
#include "server/redis/IMessagePublisher.h"

// Decorator: forwards to the inner publisher and records successful publishes.
class CountingPublisher : public IMessagePublisher {
    IMessagePublisher& inner_;
    TrafficStats& stats_;

public:
    CountingPublisher(IMessagePublisher& inner, TrafficStats& stats);
    std::int64_t publish(const std::string& channel,
                         const std::string& message) override;
};

#endif
