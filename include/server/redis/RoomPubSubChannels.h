#ifndef ROOM_PUB_SUB_CHANNELS_H
#define ROOM_PUB_SUB_CHANNELS_H

#include <optional>
#include <string>

// Step 3 Redis Pub/Sub channel names (Server_Design / plan).
// Commands:  room:{roomId}
// Updates:   room:{roomId}:updates

std::string roomCommandChannel(const std::string& roomId);
std::string roomUpdatesChannel(const std::string& roomId);

// Patterns for Auth/Edge boot-time PSUBSCRIBE.
const char* roomCommandSubscribePattern();
const char* roomUpdatesSubscribePattern();

bool isRoomUpdatesChannel(const std::string& channel);
std::optional<std::string> parseRoomIdFromCommandChannel(const std::string& channel);
std::optional<std::string> parseRoomIdFromUpdatesChannel(const std::string& channel);

#endif
