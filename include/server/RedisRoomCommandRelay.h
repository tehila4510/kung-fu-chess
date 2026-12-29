#ifndef REDIS_ROOM_COMMAND_RELAY_H
#define REDIS_ROOM_COMMAND_RELAY_H

#include "server/IRoomCommandRelay.h"
#include "server/redis/RedisClient.h"

#include <string>

// Edge → Auth seated-command relay via Redis PUBLISH room:{roomId}.
// Fire-and-forget: returns empty messages; Auth fans state back on updates.
class RedisRoomCommandRelay : public IRoomCommandRelay {
    IMessagePublisher& publisher_;
    std::string edgeId_;

public:
    RedisRoomCommandRelay(IMessagePublisher& publisher, std::string edgeId);
    ~RedisRoomCommandRelay() override;

    RedisRoomCommandRelay(const RedisRoomCommandRelay&) = delete;
    RedisRoomCommandRelay& operator=(const RedisRoomCommandRelay&) = delete;

    RoomCommandResult sendSeatCommand(
        const SeatCommandRequest& request) override;
};

#endif
