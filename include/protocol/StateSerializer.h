#ifndef PROTOCOL_STATE_SERIALIZER_H
#define PROTOCOL_STATE_SERIALIZER_H

#include "bus/GameEvent.h"
#include "engine/GameEngine.h"

#include <cstdint>
#include <string>
#include <vector>

namespace protocol {

std::string serializeGameStateJson(const GameEngine& engine,
                                   const std::vector<GameEvent>& events,
                                   const std::string& status,
                                   const std::string& reason,
                                   int whiteRating = -1, int blackRating = -1);

std::string serializeErrorJson(const std::string& reason);

// Catch-only recoverable error for client Try Again / Disconnect dialog.
std::string serializeRecoverableInternalErrorJson(bool wasSeated, int matchId);

std::string serializeWelcomeJson(char assignedColor,
                                 const std::string& whiteUsername, int whiteRating,
                                 const std::string& blackUsername, int blackRating,
                                 const std::string& roomId = "",
                                 std::int64_t userId = 0,
                                 const std::string& sessionTicket = "");

std::string serializeRoomBoundJson(const std::string& roomId);

std::string serializeAuthRequiredJson();

std::string serializeAuthOkJson(const std::string& username, int rating,
                                const std::string& role);

std::string serializeSearchingJson();

std::string serializeRoomWaitingJson(const std::string& code);

std::string serializeRoomLeftJson();

std::string serializeOpponentDisconnectedJson(int secondsRemaining);

std::string serializeOpponentReconnectedJson();

}  // namespace protocol

#endif
