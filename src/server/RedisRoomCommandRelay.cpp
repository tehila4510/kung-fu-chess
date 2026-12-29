#include "server/RedisRoomCommandRelay.h"

#include "server/redis/RoomPubSubChannels.h"
#include "server/redis/RoomPubSubEnvelopes.h"

#include <stdexcept>

RedisRoomCommandRelay::RedisRoomCommandRelay(IMessagePublisher& publisher,
                                             std::string edgeId)
    : publisher_(publisher), edgeId_(std::move(edgeId)) {}

RedisRoomCommandRelay::~RedisRoomCommandRelay() = default;

RoomCommandResult RedisRoomCommandRelay::sendSeatCommand(
    const SeatCommandRequest& request) {
    RoomCommandResult result;
    if (request.userId <= 0) {
        result.errorReason = "not_seated";
        return result;
    }
    if (request.roomId.empty()) {
        result.errorReason = "not_bound";
        return result;
    }
    if (request.wire.empty()) {
        result.errorReason = "invalid_command";
        return result;
    }

    SeatCommandEnvelope envelope;
    envelope.roomId = request.roomId;
    envelope.userId = request.userId;
    envelope.edgeId = edgeId_;
    envelope.wire = request.wire;

    try {
        publisher_.publish(roomCommandChannel(request.roomId),
                       serializeSeatCommandEnvelope(envelope));
    } catch (const std::exception&) {
        result.errorReason = "relay_unavailable";
        return result;
    }
    // Auth publishes room:{id}:updates asynchronously.
    return result;
}
