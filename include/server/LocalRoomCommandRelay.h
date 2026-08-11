#ifndef LOCAL_ROOM_COMMAND_RELAY_H
#define LOCAL_ROOM_COMMAND_RELAY_H

#include "server/IRoomCommandRelay.h"

class ConnectionRegistry;
class RoomManager;

// In-process seated-command relay for SERVER_ROLE=monolith (and CI).
class LocalRoomCommandRelay : public IRoomCommandRelay {
    RoomManager& rooms_;
    ConnectionRegistry& registry_;

public:
    LocalRoomCommandRelay(RoomManager& rooms, ConnectionRegistry& registry);
    ~LocalRoomCommandRelay() override;

    LocalRoomCommandRelay(const LocalRoomCommandRelay&) = delete;
    LocalRoomCommandRelay& operator=(const LocalRoomCommandRelay&) = delete;

    RoomCommandResult sendSeatCommand(
        const SeatCommandRequest& request) override;
};

#endif
