#ifndef ROOM_UPDATE_PUBLISHER_H
#define ROOM_UPDATE_PUBLISHER_H

#include "server/RoomManager.h"
#include "server/redis/IMessagePublisher.h"

#include <string>
#include <vector>

// Publishes one envelope with all messages to room:{roomId}:updates.
// Does nothing for an empty room id or message list; publish errors propagate.
void publishRoomUpdates(IMessagePublisher& publisher, const std::string& roomId,
                        const std::vector<OutboundMessage>& messages);

#endif
