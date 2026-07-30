#ifndef PROTOCOL_STATE_DESERIALIZER_H
#define PROTOCOL_STATE_DESERIALIZER_H

#include "bus/GameEvent.h"
#include "model/GameSnapshot.h"
#include "realtime/MotionView.h"
#include "realtime/RestView.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace protocol {

enum class RemoteMessageKind {
    AuthRequired,
    AuthOk,
    Error,
    Searching,
    RoomWaiting,
    RoomLeft,
    Welcome,
    RoomBound,
    State,
    Disconnected,
    OpponentDisconnected,
    OpponentReconnected,
    Unknown
};

struct AuthOkPayload {
    std::string username;
    int rating = 0;
    std::string role;
};

struct WelcomePayload {
    char color = '?';
    std::string message;
    std::string whiteUsername;
    int whiteRating = 0;
    std::string blackUsername;
    int blackRating = 0;
    std::string roomId;
    std::int64_t userId = 0;
    std::string sessionTicket;
};

struct RoomWaitingPayload {
    std::string code;
};

struct RemoteStatePayload {
    std::string status;
    std::string reason;
    bool gameOver = false;
    GameSnapshot snapshot;
    std::vector<MotionView> motions;
    std::vector<RestView> rests;
    std::vector<GameEvent> events;
    bool hasRatings = false;
    int whiteRating = 0;
    int blackRating = 0;
};

struct OpponentDisconnectedPayload {
    int secondsRemaining = 0;
};

struct RemoteMessage {
    RemoteMessageKind kind = RemoteMessageKind::Unknown;
    std::string reason;
    bool recoverable = false;
    bool wasSeated = false;
    int errorMatchId = -1;
    AuthOkPayload authOk;
    WelcomePayload welcome;
    RoomWaitingPayload roomWaiting;
    RemoteStatePayload state;
    OpponentDisconnectedPayload opponentDisconnected;
};

// Parse one inbound JSON text frame. Never throws for malformed JSON — returns Unknown.
RemoteMessage deserializeRemoteMessage(const std::string& jsonText);

}  // namespace protocol

#endif
