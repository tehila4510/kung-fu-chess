#include "server/ConnectionRegistry.h"

MatchQueue::PlayerId ConnectionRegistry::registerConnection(ConnectionHdl hdl) {
    ClientConn client;
    client.playerId = nextPlayerId_++;
    clients_[hdl] = client;
    playerToHdl_[client.playerId] = hdl;
    return client.playerId;
}

void ConnectionRegistry::removeConnection(ConnectionHdl hdl) {
    auto clientIt = clients_.find(hdl);
    if (clientIt == clients_.end()) {
        return;
    }
    playerToHdl_.erase(clientIt->second.playerId);
    if (clientIt->second.userId != 0) {
        userToHdl_.erase(clientIt->second.userId);
    }
    clients_.erase(clientIt);
}

ClientConn* ConnectionRegistry::getClient(ConnectionHdl hdl) {
    auto it = clients_.find(hdl);
    if (it == clients_.end()) {
        return nullptr;
    }
    return &it->second;
}

const ClientConn* ConnectionRegistry::getClient(ConnectionHdl hdl) const {
    auto it = clients_.find(hdl);
    if (it == clients_.end()) {
        return nullptr;
    }
    return &it->second;
}

std::optional<ConnectionHdl> ConnectionRegistry::hdlForPlayer(
    MatchQueue::PlayerId id) const {
    auto it = playerToHdl_.find(id);
    if (it == playerToHdl_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::optional<ConnectionHdl> ConnectionRegistry::hdlForUserId(
    std::int64_t userId) const {
    if (userId == 0) {
        return std::nullopt;
    }
    auto it = userToHdl_.find(userId);
    if (it == userToHdl_.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool ConnectionRegistry::usernameAlreadyConnected(
    const std::string& username) const {
    for (const auto& entry : clients_) {
        if (entry.second.state == ClientState::PendingAuth) {
            continue;
        }
        if (entry.second.username == username) {
            return true;
        }
    }
    return false;
}

int ConnectionRegistry::seatedCount() const {
    int count = 0;
    for (const auto& entry : clients_) {
        if (entry.second.state == ClientState::Seated) {
            ++count;
        }
    }
    return count;
}

std::size_t ConnectionRegistry::size() const {
    return clients_.size();
}

void ConnectionRegistry::setAuthenticated(ConnectionHdl hdl,
                                          const std::string& username,
                                          int rating, std::int64_t userId) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    if (client->userId != 0 && client->userId != userId) {
        userToHdl_.erase(client->userId);
    }
    client->username = username;
    client->rating = rating;
    client->userId = userId;
    client->state = ClientState::Authenticated;
    client->matchId = -1;
    client->color = '?';
    client->roomCode.clear();
    client->roomBound = false;
    client->boundRoomId.clear();
    if (userId != 0) {
        userToHdl_[userId] = hdl;
    }
}

void ConnectionRegistry::setViewer(ConnectionHdl hdl, const std::string& username,
                                   int rating, int matchId) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->username = username;
    client->rating = rating;
    client->state = ClientState::Viewer;
    client->matchId = matchId;
    client->color = '?';
    client->roomCode.clear();
}

void ConnectionRegistry::setQueued(ConnectionHdl hdl) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->state = ClientState::Queued;
}

void ConnectionRegistry::setAuthenticatedFromQueue(ConnectionHdl hdl) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->state = ClientState::Authenticated;
    client->matchId = -1;
    client->color = '?';
    client->roomCode.clear();
}

void ConnectionRegistry::setWaitingInRoom(ConnectionHdl hdl,
                                          const std::string& roomCode) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->state = ClientState::WaitingInRoom;
    client->matchId = -1;
    client->color = '?';
    client->roomCode = roomCode;
}

void ConnectionRegistry::setAuthenticatedFromWaiting(ConnectionHdl hdl) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->state = ClientState::Authenticated;
    client->matchId = -1;
    client->color = '?';
    client->roomCode.clear();
}

void ConnectionRegistry::setSeated(ConnectionHdl hdl, int matchId, char color) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->state = ClientState::Seated;
    client->matchId = matchId;
    client->color = color;
    client->roomCode.clear();
}

void ConnectionRegistry::clearSeat(ConnectionHdl hdl) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->state = ClientState::Authenticated;
    client->matchId = -1;
    client->color = '?';
    client->roomCode.clear();
    client->roomBound = false;
    client->boundRoomId.clear();
}

void ConnectionRegistry::setRoomBound(ConnectionHdl hdl,
                                     const std::string& roomId) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->roomBound = true;
    client->boundRoomId = roomId;
}

void ConnectionRegistry::clearRoomBound(ConnectionHdl hdl) {
    ClientConn* client = getClient(hdl);
    if (client == nullptr) {
        return;
    }
    client->roomBound = false;
    client->boundRoomId.clear();
}
