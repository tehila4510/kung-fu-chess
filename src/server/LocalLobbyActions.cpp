#include "server/LocalLobbyActions.h"

#include "protocol/StateSerializer.h"
#include "util/Logger.h"

#include <sstream>

LocalLobbyActions::LocalLobbyActions(RoomManager& rooms,
                                     MatchCoordinator& matchCoordinator,
                                     const ConnectionRegistry& registry,
                                     ClientNotifier& notifier, Logger& logger)
    : rooms_(rooms),
      matchCoordinator_(matchCoordinator),
      registry_(registry),
      notifier_(notifier),
      logger_(logger) {}

void LocalLobbyActions::deliver(ConnectionHdl hdl,
                                const RoomCommandResult& result) {
    if (!result.errorReason.empty()) {
        notifier_.send(hdl, protocol::serializeErrorJson(result.errorReason));
        return;
    }
    notifier_.sendAll(result.messages);
}

void LocalLobbyActions::play(ConnectionHdl hdl) {
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr) {
        return;
    }
    if (client->state == ClientState::WaitingInRoom) {
        notifier_.send(hdl, protocol::serializeErrorJson("already_in_room"));
        return;
    }
    const MatchPlayResult play = matchCoordinator_.play(hdl);
    if (play.kind == MatchPlayResult::Kind::Rejected) {
        notifier_.send(hdl, protocol::serializeErrorJson(play.rejectReason));
        return;
    }
    const ClientConn* after = registry_.getClient(hdl);
    if (after != nullptr) {
        std::ostringstream oss;
        oss << "Player " << after->username << " entered queue (rating "
            << after->rating << ")";
        logger_.log(LogLevel::Info, "Matchmaking", oss.str());
    }
    if (play.kind == MatchPlayResult::Kind::Searching) {
        notifier_.send(hdl, protocol::serializeSearchingJson());
        return;
    }
    notifier_.sendAll(rooms_.createMatch(play.white, play.black, true));
}

void LocalLobbyActions::createRoom(ConnectionHdl hdl, const std::string& code) {
    deliver(hdl, rooms_.createWaitingRoom(hdl, code));
}

void LocalLobbyActions::joinRoom(ConnectionHdl hdl, const std::string& code) {
    deliver(hdl, rooms_.joinWaitingRoom(hdl, code));
}

void LocalLobbyActions::leaveRoom(ConnectionHdl hdl) {
    deliver(hdl, rooms_.cancelWaitingRoom(hdl));
}

void LocalLobbyActions::resign(ConnectionHdl hdl) {
    deliver(hdl, rooms_.resignSeat(hdl));
}

void LocalLobbyActions::stopWatching(ConnectionHdl hdl) {
    deliver(hdl, rooms_.leaveSpectator(hdl));
}
