#include "server/CountingPublisher.h"

CountingPublisher::CountingPublisher(IMessagePublisher& inner,
                                     TrafficStats& stats)
    : inner_(inner), stats_(stats) {}

std::int64_t CountingPublisher::publish(const std::string& channel,
                                        const std::string& message) {
    const std::int64_t receivers = inner_.publish(channel, message);
    stats_.recordRedisOut(message);
    return receivers;
}
