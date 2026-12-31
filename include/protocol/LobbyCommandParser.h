#ifndef LOBBY_COMMAND_PARSER_H
#define LOBBY_COMMAND_PARSER_H

#include <string>

namespace protocol {

// Other covers everything that is not a lobby command (moves, BIND_ROOM, ...).
enum class LobbyCommandKind { Play, CreateRoom, JoinRoom, LeaveRoom, Other };

struct LobbyCommand {
    LobbyCommandKind kind = LobbyCommandKind::Other;
    // False when CREATE_ROOM / JOIN_ROOM is not followed by a proper argument.
    bool wellFormed = true;
    // Room code exactly as sent; empty asks CREATE_ROOM to generate one.
    std::string code;
};

// Splits a client line only; room code rules are checked by RoomManager.
LobbyCommand parseLobbyCommand(const std::string& line);

}  // namespace protocol

#endif
