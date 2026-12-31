#include "server/RelayLobbyActions.h"

#include "protocol/StateSerializer.h"

#include <utility>

RelayLobbyActions::RelayLobbyActions(ConnectionRegistry& registry,
                                     ClientNotifier& notifier,
                                     std::string edgeId, PublishFn publish)
    : registry_(registry),
      notifier_(notifier),
      edgeId_(std::move(edgeId)),
      publish_(std::move(publish)) {}

AuthInboxEnvelope RelayLobbyActions::envelopeFor(
    const ClientConn& client) const {
    AuthInboxEnvelope envelope;
    envelope.userId = client.userId;
    envelope.edgeId = edgeId_;
    envelope.username = client.username;
    envelope.rating = client.rating;
    return envelope;
}

bool RelayLobbyActions::forward(ConnectionHdl hdl,
                                const AuthInboxEnvelope& envelope) {
    if (publish_(envelope)) {
        return true;
    }
    notifier_.send(hdl, protocol::serializeErrorJson("relay_unavailable"));
    return false;
}

void RelayLobbyActions::forwardRoomRequest(ConnectionHdl hdl,
                                           const std::string& type,
                                           const std::string& code) {
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr) {
        return;
    }
    AuthInboxEnvelope envelope = envelopeFor(*client);
    envelope.type = type;
    envelope.code = code;
    forward(hdl, envelope);
}

void RelayLobbyActions::play(ConnectionHdl hdl) {
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr) {
        return;
    }
    if (client->state == ClientState::WaitingInRoom) {
        notifier_.send(hdl, protocol::serializeErrorJson("already_in_room"));
        return;
    }
    if (client->state == ClientState::Queued) {
        notifier_.send(hdl, protocol::serializeErrorJson("already_searching"));
        return;
    }
    AuthInboxEnvelope envelope = envelopeFor(*client);
    envelope.type = "play";
    // Queued before publishing, so a second PLAY is refused right away.
    registry_.setQueued(hdl);
    if (!forward(hdl, envelope)) {
        registry_.setAuthenticatedFromQueue(hdl);
    }
}

void RelayLobbyActions::createRoom(ConnectionHdl hdl, const std::string& code) {
    forwardRoomRequest(hdl, "create_room", code);
}

void RelayLobbyActions::joinRoom(ConnectionHdl hdl, const std::string& code) {
    forwardRoomRequest(hdl, "join_room", code);
}

void RelayLobbyActions::leaveRoom(ConnectionHdl hdl) {
    forwardRoomRequest(hdl, "leave_room", "");
}

void RelayLobbyActions::resign(ConnectionHdl hdl) {
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr) {
        return;
    }
    AuthInboxEnvelope envelope = envelopeFor(*client);
    envelope.type = "resign";
    if (!client->boundRoomId.empty()) {
        envelope.roomId = client->boundRoomId;
    } else if (client->matchId >= 0) {
        envelope.roomId = std::to_string(client->matchId);
    }
    forward(hdl, envelope);
}

// The viewer list is on Auth, so leaving is its decision too.
void RelayLobbyActions::stopWatching(ConnectionHdl hdl) {
    forwardRoomRequest(hdl, "leave_room", "");
}
