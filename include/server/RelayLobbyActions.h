#ifndef RELAY_LOBBY_ACTIONS_H
#define RELAY_LOBBY_ACTIONS_H

#include "server/ClientNotifier.h"
#include "server/ILobbyActions.h"
#include "server/redis/ControlPubSubEnvelopes.h"

#include <functional>
#include <string>

// Edge: forwards every request to Auth, which answers through the edge inbox.
class RelayLobbyActions : public ILobbyActions {
public:
    // Returns false when Auth cannot be reached.
    using PublishFn = std::function<bool(const AuthInboxEnvelope&)>;

private:
    ConnectionRegistry& registry_;
    ClientNotifier& notifier_;
    std::string edgeId_;
    PublishFn publish_;

    // The sender's identity; type is left for the caller.
    AuthInboxEnvelope envelopeFor(const ClientConn& client) const;
    // Publishes; tells the client when that fails.
    bool forward(ConnectionHdl hdl, const AuthInboxEnvelope& envelope);
    void forwardRoomRequest(ConnectionHdl hdl, const std::string& type,
                            const std::string& code);

public:
    RelayLobbyActions(ConnectionRegistry& registry, ClientNotifier& notifier,
                      std::string edgeId, PublishFn publish);

    void play(ConnectionHdl hdl) override;
    void createRoom(ConnectionHdl hdl, const std::string& code) override;
    void joinRoom(ConnectionHdl hdl, const std::string& code) override;
    void leaveRoom(ConnectionHdl hdl) override;
    void resign(ConnectionHdl hdl) override;
    void stopWatching(ConnectionHdl hdl) override;
};

#endif
