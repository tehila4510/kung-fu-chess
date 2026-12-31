#include "protocol/LobbyCommandParser.h"

#include <cstddef>

namespace protocol {

namespace {

const std::string kPlay = "PLAY";
const std::string kCreateRoom = "CREATE_ROOM";
const std::string kJoinRoom = "JOIN_ROOM";
const std::string kLeaveRoom = "LEAVE_ROOM";

bool startsWith(const std::string& line, const std::string& prefix) {
    return line.rfind(prefix, 0) == 0;
}

// True when a space follows the command; `code` gets the rest of the line.
bool takeCode(const std::string& line, const std::string& command,
              std::string& code) {
    const std::size_t space = command.size();
    if (line.size() <= space || line[space] != ' ') {
        return false;
    }
    code = line.substr(space + 1);
    return true;
}

}  // namespace

LobbyCommand parseLobbyCommand(const std::string& line) {
    LobbyCommand command;
    if (line == kPlay) {
        command.kind = LobbyCommandKind::Play;
    } else if (line == kLeaveRoom) {
        command.kind = LobbyCommandKind::LeaveRoom;
    } else if (startsWith(line, kCreateRoom)) {
        command.kind = LobbyCommandKind::CreateRoom;
        command.wellFormed =
            line == kCreateRoom || takeCode(line, kCreateRoom, command.code);
    } else if (startsWith(line, kJoinRoom)) {
        command.kind = LobbyCommandKind::JoinRoom;
        // Unlike CREATE_ROOM, joining needs a non-empty code.
        command.wellFormed =
            takeCode(line, kJoinRoom, command.code) && !command.code.empty();
    }
    return command;
}

}  // namespace protocol
