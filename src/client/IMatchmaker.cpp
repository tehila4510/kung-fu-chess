#include "client/IMatchmaker.h"

#include "client/InternalErrorDialog.h"
#include "client/RemoteStateSource.h"
#include "client/ResignConfirmDialog.h"
#include "client/WebSocketClient.h"

namespace client {

void NoOpMatchmaker::requestPlay() {}

bool NoOpMatchmaker::isPlayVisible() const {
    return false;
}

bool NoOpMatchmaker::isRoomEntryVisible() const {
    return false;
}

bool NoOpMatchmaker::isLeaveRoomVisible() const {
    return false;
}

void NoOpMatchmaker::requestCreateRoom(const std::string& /*codeOrEmpty*/) {}

void NoOpMatchmaker::requestJoinRoom(const std::string& /*code*/) {}

void NoOpMatchmaker::requestLeaveRoom() {}

void NoOpMatchmaker::processPendingDialogs() {}

std::string NoOpMatchmaker::statusLine() const {
    return "";
}

std::string NoOpMatchmaker::bannerText() const {
    return "";
}

std::string NoOpMatchmaker::whiteSeatName() const {
    return "";
}

int NoOpMatchmaker::whiteSeatRating() const {
    return 0;
}

std::string NoOpMatchmaker::blackSeatName() const {
    return "";
}

int NoOpMatchmaker::blackSeatRating() const {
    return 0;
}

WsMatchmaker::WsMatchmaker(WebSocketClient& client, RemoteStateSource& remote)
    : client_(client), remote_(remote) {}

void WsMatchmaker::requestPlay() {
    if (!remote_.isPlayVisible()) {
        return;
    }
    remote_.notePlayRequested();
    client_.send("PLAY");
}

bool WsMatchmaker::isPlayVisible() const {
    return remote_.isPlayVisible();
}

bool WsMatchmaker::isRoomEntryVisible() const {
    return remote_.isRoomEntryVisible();
}

bool WsMatchmaker::isLeaveRoomVisible() const {
    return remote_.isLeaveRoomVisible();
}

void WsMatchmaker::requestCreateRoom(const std::string& codeOrEmpty) {
    if (!remote_.isRoomEntryVisible()) {
        return;
    }
    if (codeOrEmpty.empty()) {
        client_.send("CREATE_ROOM");
    } else {
        client_.send("CREATE_ROOM " + codeOrEmpty);
    }
}

void WsMatchmaker::requestJoinRoom(const std::string& code) {
    if (!remote_.isRoomEntryVisible()) {
        return;
    }
    client_.send("JOIN_ROOM " + code);
}

void WsMatchmaker::requestLeaveRoom() {
    if (!remote_.isLeaveRoomVisible()) {
        return;
    }
    if (remote_.requiresLeaveConfirmation()) {
        remote_.setPendingResignConfirm();
        return;
    }
    client_.send("LEAVE_ROOM");
}

void WsMatchmaker::processPendingDialogs() {
    if (remote_.hasPendingInternalError()) {
        const InternalErrorContext ctx = remote_.pendingInternalError();
        // Clear before showing so a re-entrant advance cannot stack dialogs.
        remote_.clearPendingInternalError();
        const InternalErrorDialogAction action =
            showInternalErrorDialog(ctx.wasSeated, ctx.matchId);
        if (action == InternalErrorDialogAction::Disconnect) {
            remote_.userInitiatedDisconnect();
        }
        return;
    }
    if (!remote_.hasPendingResignConfirm()) {
        return;
    }
    remote_.clearPendingResignConfirm();
    const ResignConfirmDialogAction action = showResignConfirmDialog();
    if (action == ResignConfirmDialogAction::ConfirmResign) {
        client_.send("LEAVE_ROOM");
    }
}

std::string WsMatchmaker::statusLine() const {
    return remote_.statusLine();
}

std::string WsMatchmaker::bannerText() const {
    return remote_.bannerText();
}

std::string WsMatchmaker::whiteSeatName() const {
    return remote_.whiteUsername();
}

int WsMatchmaker::whiteSeatRating() const {
    return remote_.whiteRating();
}

std::string WsMatchmaker::blackSeatName() const {
    return remote_.blackUsername();
}

int WsMatchmaker::blackSeatRating() const {
    return remote_.blackRating();
}

}  // namespace client
