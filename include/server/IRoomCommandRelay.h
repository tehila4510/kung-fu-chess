#ifndef I_ROOM_COMMAND_RELAY_H
#define I_ROOM_COMMAND_RELAY_H

#include "server/RoomManager.h"

#include <cstdint>
#include <string>

struct SeatCommandRequest {
    std::string roomId;
    std::int64_t userId = 0;
    std::string wire;
};

class IRoomCommandRelay {
public:
    virtual ~IRoomCommandRelay() = default;

    virtual RoomCommandResult sendSeatCommand(
        const SeatCommandRequest& request) = 0;
};

#endif
