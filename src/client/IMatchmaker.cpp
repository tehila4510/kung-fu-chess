#include "client/IMatchmaker.h"

#include "client/RemoteStateSource.h"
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

std::string NoOpMatchmaker::statusLine() const {
    return "";
}

std::string NoOpMatchmaker::bannerText() const {
    return "";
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
    client_.send("LEAVE_ROOM");
}

std::string WsMatchmaker::statusLine() const {
    return remote_.statusLine();
}

std::string WsMatchmaker::bannerText() const {
    return remote_.bannerText();
}

}  // namespace client
