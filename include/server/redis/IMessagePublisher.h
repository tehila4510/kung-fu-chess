#ifndef I_MESSAGE_PUBLISHER_H
#define I_MESSAGE_PUBLISHER_H

#include <cstdint>
#include <string>

// Outbound port for publishing a message to a channel.
class IMessagePublisher {
public:
    virtual ~IMessagePublisher() = default;

    // Returns the number of receivers; throws when publishing fails.
    virtual std::int64_t publish(const std::string& channel,
                                 const std::string& message) = 0;
};

#endif
