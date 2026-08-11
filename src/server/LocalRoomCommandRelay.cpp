#include "server/LocalRoomCommandRelay.h"

#include "server/ConnectionRegistry.h"
#include "server/RoomManager.h"

LocalRoomCommandRelay::LocalRoomCommandRelay(RoomManager& rooms,
                                             ConnectionRegistry& registry)
    : rooms_(rooms), registry_(registry) {}

LocalRoomCommandRelay::~LocalRoomCommandRelay() = default;

RoomCommandResult LocalRoomCommandRelay::sendSeatCommand(
    const SeatCommandRequest& request) {
    RoomCommandResult result;
    if (request.userId <= 0) {
        result.errorReason = "not_seated";
        return result;
    }

    const auto hdl = registry_.hdlForUserId(request.userId);
    if (!hdl.has_value()) {
        result.errorReason = "not_seated";
        return result;
    }

    const ClientConn* client = registry_.getClient(*hdl);
    if (client == nullptr || client->state != ClientState::Seated ||
        client->matchId < 0) {
        result.errorReason = "not_seated";
        return result;
    }

    if (!request.roomId.empty()) {
        const std::string matchRoomId = std::to_string(client->matchId);
        if (request.roomId != matchRoomId &&
            request.roomId != client->boundRoomId) {
            result.errorReason = "ticket_mismatch";
            return result;
        }
    }

    return rooms_.handleSeatedCommand(*hdl, request.wire);
}
