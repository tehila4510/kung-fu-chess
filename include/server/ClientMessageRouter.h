#ifndef CLIENT_MESSAGE_ROUTER_H
#define CLIENT_MESSAGE_ROUTER_H

#include "protocol/LobbyCommandParser.h"
#include "server/ClientNotifier.h"
#include "server/ILobbyActions.h"
#include "server/IRoomCommandRelay.h"
#include "server/RoomManager.h"
#include "server/redis/SessionTicketService.h"

#include <functional>
#include <string>

// Sends each client line to whoever handles it in the client's current state.
class ClientMessageRouter {
public:
    // Handles a line from a client that has not authenticated yet.
    using AuthFn =
        std::function<void(ConnectionHdl, const std::string& line)>;

private:
    using Handler = void (ClientMessageRouter::*)(ConnectionHdl,
                                                  const ClientConn&,
                                                  const std::string&);

    ConnectionRegistry& registry_;
    ClientNotifier& notifier_;
    RoomManager& rooms_;
    SessionTicketService& tickets_;
    ILobbyActions& lobby_;
    IRoomCommandRelay& seatRelay_;
    AuthFn authenticate_;

    void onPendingAuth(ConnectionHdl hdl, const ClientConn& client,
                       const std::string& line);
    void onViewer(ConnectionHdl hdl, const ClientConn& client,
                  const std::string& line);
    // Authenticated, Queued and WaitingInRoom.
    void onLobby(ConnectionHdl hdl, const ClientConn& client,
                 const std::string& line);
    void onSeated(ConnectionHdl hdl, const ClientConn& client,
                  const std::string& line);
    // BIND_ROOM <roomId> <sessionTicket>
    void bindRoom(ConnectionHdl hdl, const ClientConn& client,
                  const std::string& line);
    void sendError(ConnectionHdl hdl, const std::string& reason);

public:
    ClientMessageRouter(ConnectionRegistry& registry, ClientNotifier& notifier,
                        RoomManager& rooms, SessionTicketService& tickets,
                        ILobbyActions& lobby, IRoomCommandRelay& seatRelay,
                        AuthFn authenticate);

    // Lines from unknown connections are ignored.
    void route(ConnectionHdl hdl, const std::string& line);
};

#endif
