#include "server/RoomUpdatePublisher.h"

#include "server/redis/RoomPubSubChannels.h"
#include "server/redis/RoomPubSubEnvelopes.h"

void publishRoomUpdates(IMessagePublisher& publisher, const std::string& roomId,
                        const std::vector<OutboundMessage>& messages) {
    if (roomId.empty() || messages.empty()) {
        return;
    }
    RoomUpdatesEnvelope envelope;
    envelope.roomId = roomId;
    envelope.payloads = messages;
    publisher.publish(roomUpdatesChannel(roomId),
                      serializeRoomUpdatesEnvelope(envelope));
}
