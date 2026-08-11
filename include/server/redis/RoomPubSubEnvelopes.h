#ifndef ROOM_PUB_SUB_ENVELOPES_H
#define ROOM_PUB_SUB_ENVELOPES_H

#include "server/RoomManager.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct SeatCommandEnvelope {
    std::string roomId;
    std::int64_t userId = 0;
    std::string edgeId;
    std::string wire;
};

struct RoomUpdatesEnvelope {
    std::string roomId;
    std::vector<OutboundMessage> payloads;
};

std::string serializeSeatCommandEnvelope(const SeatCommandEnvelope& envelope);
std::optional<SeatCommandEnvelope> parseSeatCommandEnvelope(const std::string& jsonText);

std::string serializeRoomUpdatesEnvelope(const RoomUpdatesEnvelope& envelope);
std::optional<RoomUpdatesEnvelope> parseRoomUpdatesEnvelope(const std::string& jsonText);

#endif
