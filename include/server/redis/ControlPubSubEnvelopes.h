#ifndef CONTROL_PUB_SUB_ENVELOPES_H
#define CONTROL_PUB_SUB_ENVELOPES_H

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Edge → Auth control inbox.
struct AuthInboxEnvelope {
    std::string type;  // play|create_room|join_room|leave_room|disconnect|rebind|resign
    std::int64_t userId = 0;
    std::string edgeId;
    std::string username;
    int rating = 0;
    std::string roomId;
    std::string code;
};

// Auth → Edge: mutate local ClientConn FSM (optional) + deliver JSON bodies.
struct EdgeClientDirective {
    std::int64_t userId = 0;
    // authenticated|queued|waiting|seated|viewer|clear_seat|"" (no change)
    std::string setState;
    int matchId = -1;
    char color = '?';
    std::string roomCode;
    bool setRoomBound = false;
    bool roomBound = false;
    std::string boundRoomId;
    std::vector<std::string> messages;
};

struct EdgeInboxEnvelope {
    std::string type = "edge_deliver";
    std::vector<EdgeClientDirective> directives;
};

std::string serializeAuthInboxEnvelope(const AuthInboxEnvelope& envelope);
std::optional<AuthInboxEnvelope> parseAuthInboxEnvelope(const std::string& jsonText);

std::string serializeEdgeInboxEnvelope(const EdgeInboxEnvelope& envelope);
std::optional<EdgeInboxEnvelope> parseEdgeInboxEnvelope(const std::string& jsonText);

#endif
