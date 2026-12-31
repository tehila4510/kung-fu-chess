#include "server/ClientMessageRouter.h"

#include "protocol/StateSerializer.h"

#include <unordered_map>
#include <utility>

namespace {

const std::string kBindRoomPrefix = "BIND_ROOM ";

}  // namespace

ClientMessageRouter::ClientMessageRouter(
    ConnectionRegistry& registry, ClientNotifier& notifier, RoomManager& rooms,
    SessionTicketService& tickets, ILobbyActions& lobby,
    IRoomCommandRelay& seatRelay, AuthFn authenticate)
    : registry_(registry),
      notifier_(notifier),
      rooms_(rooms),
      tickets_(tickets),
      lobby_(lobby),
      seatRelay_(seatRelay),
      authenticate_(std::move(authenticate)) {}

void ClientMessageRouter::route(ConnectionHdl hdl, const std::string& line) {
    static const std::unordered_map<ClientState, Handler> kHandlers = {
        {ClientState::PendingAuth, &ClientMessageRouter::onPendingAuth},
        {ClientState::Viewer, &ClientMessageRouter::onViewer},
        {ClientState::Authenticated, &ClientMessageRouter::onLobby},
        {ClientState::Queued, &ClientMessageRouter::onLobby},
        {ClientState::WaitingInRoom, &ClientMessageRouter::onLobby},
        {ClientState::Seated, &ClientMessageRouter::onSeated},
    };

    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr) {
        return;
    }
    const auto it = kHandlers.find(client->state);
    if (it == kHandlers.end()) {
        sendError(hdl, "not_seated");
        return;
    }
    (this->*(it->second))(hdl, *client, line);
}

void ClientMessageRouter::sendError(ConnectionHdl hdl,
                                    const std::string& reason) {
    notifier_.send(hdl, protocol::serializeErrorJson(reason));
}

void ClientMessageRouter::onPendingAuth(ConnectionHdl hdl,
                                        const ClientConn& /*client*/,
                                        const std::string& line) {
    authenticate_(hdl, line);
}

void ClientMessageRouter::onViewer(ConnectionHdl hdl,
                                   const ClientConn& /*client*/,
                                   const std::string& line) {
    const protocol::LobbyCommandKind kind =
        protocol::parseLobbyCommand(line).kind;
    // Watching is always local, also on Edge.
    if (kind == protocol::LobbyCommandKind::LeaveRoom) {
        const RoomCommandResult left = rooms_.leaveSpectator(hdl);
        if (!left.errorReason.empty()) {
            sendError(hdl, left.errorReason);
            return;
        }
        notifier_.sendAll(left.messages);
        return;
    }
    sendError(hdl, kind != protocol::LobbyCommandKind::Other
                       ? "viewer_cannot_play"
                       : "viewer_readonly");
}

void ClientMessageRouter::onLobby(ConnectionHdl hdl,
                                  const ClientConn& /*client*/,
                                  const std::string& line) {
    using protocol::LobbyCommandKind;
    const protocol::LobbyCommand command = protocol::parseLobbyCommand(line);
    const bool needsCode = command.kind == LobbyCommandKind::CreateRoom ||
                           command.kind == LobbyCommandKind::JoinRoom;
    if (needsCode && !command.wellFormed) {
        sendError(hdl, "invalid_room_code");
    } else if (command.kind == LobbyCommandKind::CreateRoom) {
        lobby_.createRoom(hdl, command.code);
    } else if (command.kind == LobbyCommandKind::JoinRoom) {
        lobby_.joinRoom(hdl, command.code);
    } else if (command.kind == LobbyCommandKind::LeaveRoom) {
        lobby_.leaveRoom(hdl);
    } else if (command.kind == LobbyCommandKind::Play) {
        lobby_.play(hdl);
    } else {
        sendError(hdl, "not_seated");
    }
}

void ClientMessageRouter::onSeated(ConnectionHdl hdl, const ClientConn& client,
                                   const std::string& line) {
    if (line.rfind(kBindRoomPrefix, 0) == 0) {
        bindRoom(hdl, client, line);
        return;
    }
    if (protocol::parseLobbyCommand(line).kind ==
        protocol::LobbyCommandKind::LeaveRoom) {
        lobby_.resign(hdl);
        return;
    }

    SeatCommandRequest request;
    request.userId = client.userId;
    request.wire = line;
    if (!client.boundRoomId.empty()) {
        request.roomId = client.boundRoomId;
    } else if (client.matchId >= 0) {
        request.roomId = std::to_string(client.matchId);
    }
    const RoomCommandResult result = seatRelay_.sendSeatCommand(request);
    if (!result.errorReason.empty()) {
        sendError(hdl, result.errorReason);
        return;
    }
    notifier_.sendAll(result.messages);
}

void ClientMessageRouter::bindRoom(ConnectionHdl hdl, const ClientConn& client,
                                   const std::string& line) {
    if (client.matchId < 0) {
        sendError(hdl, "not_seated");
        return;
    }

    const std::string rest = line.substr(kBindRoomPrefix.size());
    const auto space = rest.find(' ');
    if (space == std::string::npos || space == 0 || space + 1 >= rest.size()) {
        sendError(hdl, "invalid_ticket");
        return;
    }
    const std::string roomId = rest.substr(0, space);
    const std::string ticket = rest.substr(space + 1);
    const std::string expectedRoomId = std::to_string(client.matchId);

    if (client.roomBound && client.boundRoomId == expectedRoomId &&
        roomId == expectedRoomId) {
        notifier_.send(hdl, protocol::serializeRoomBoundJson(expectedRoomId));
        return;
    }

    if (roomId != expectedRoomId) {
        sendError(hdl, "ticket_mismatch");
        return;
    }

    const SessionTicketStatus status =
        tickets_.validate(ticket, client.userId, expectedRoomId);
    if (status != SessionTicketStatus::Ok) {
        sendError(hdl, toString(status));
        return;
    }

    registry_.setRoomBound(hdl, expectedRoomId);
    notifier_.send(hdl, protocol::serializeRoomBoundJson(expectedRoomId));
}
