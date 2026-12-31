#ifndef LOCAL_LOBBY_ACTIONS_H
#define LOCAL_LOBBY_ACTIONS_H

#include "server/ClientNotifier.h"
#include "server/ILobbyActions.h"
#include "server/MatchCoordinator.h"
#include "server/RoomManager.h"

class Logger;

// Monolith: rooms and matchmaking live in this process.
class LocalLobbyActions : public ILobbyActions {
    RoomManager& rooms_;
    MatchCoordinator& matchCoordinator_;
    const ConnectionRegistry& registry_;
    ClientNotifier& notifier_;
    Logger& logger_;

    // Sends the error to the caller, or the messages to whoever they are for.
    void deliver(ConnectionHdl hdl, const RoomCommandResult& result);

public:
    LocalLobbyActions(RoomManager& rooms, MatchCoordinator& matchCoordinator,
                      const ConnectionRegistry& registry,
                      ClientNotifier& notifier, Logger& logger);

    void play(ConnectionHdl hdl) override;
    void createRoom(ConnectionHdl hdl, const std::string& code) override;
    void joinRoom(ConnectionHdl hdl, const std::string& code) override;
    void leaveRoom(ConnectionHdl hdl) override;
    void resign(ConnectionHdl hdl) override;
    void stopWatching(ConnectionHdl hdl) override;
};

#endif
