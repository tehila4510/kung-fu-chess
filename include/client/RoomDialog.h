#ifndef CLIENT_ROOM_DIALOG_H
#define CLIENT_ROOM_DIALOG_H

#include <string>

namespace client {

enum class RoomDialogAction {
    Cancel,
    Create,
    Join
};

struct RoomDialogResult {
    RoomDialogAction action = RoomDialogAction::Cancel;
    std::string code;
};

// Native Win32 modal: textbox + Create / Join / Cancel. Blocks until closed.
// Cancel leaves action=Cancel and sends no wire traffic (caller must not send).
RoomDialogResult showRoomDialog();

}  // namespace client

#endif
