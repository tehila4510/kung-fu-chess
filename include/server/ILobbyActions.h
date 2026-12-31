#ifndef I_LOBBY_ACTIONS_H
#define I_LOBBY_ACTIONS_H

#include "server/ConnectionRegistry.h"

#include <string>

// What a connected player may ask for outside the game itself. Each call
// answers the client; the server role decides where the work is done.
class ILobbyActions {
public:
    virtual ~ILobbyActions() = default;

    virtual void play(ConnectionHdl hdl) = 0;
    // An empty code asks for a generated one.
    virtual void createRoom(ConnectionHdl hdl, const std::string& code) = 0;
    virtual void joinRoom(ConnectionHdl hdl, const std::string& code) = 0;
    // Leaves a room before being seated.
    virtual void leaveRoom(ConnectionHdl hdl) = 0;
    // Leaves a seat in a live match.
    virtual void resign(ConnectionHdl hdl) = 0;
    // A viewer stops watching a live match.
    virtual void stopWatching(ConnectionHdl hdl) = 0;
};

#endif
