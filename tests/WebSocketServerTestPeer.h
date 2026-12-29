#ifndef WEB_SOCKET_SERVER_TEST_PEER_H
#define WEB_SOCKET_SERVER_TEST_PEER_H

#include "server/WebSocketServer.h"

#include <memory>
#include <string>
#include <vector>

// Test-only access to WebSocketServer internals.
struct WebSocketServerTestPeer {
    static ConnectionRegistry& registry(WebSocketServer& server);
    static void setAuthContainerId(WebSocketServer& server,
                                   const std::string& id);
    static bool invokePublishControl(WebSocketServer& server,
                                     const AuthInboxEnvelope& envelope);
    static void setRole(WebSocketServer& server, ServerRole role);
    // Records one message, makes the report due and runs a single tick.
    static void invokeTickWithDueReport(WebSocketServer& server);
    static std::size_t reportCount(const WebSocketServer& server);
    static TrafficSnapshot traffic(const WebSocketServer& server);
    static void invokeOnMessage(WebSocketServer& server, ConnectionHdl hdl,
                                const std::string& payload);
    static void invokeOnClose(WebSocketServer& server, ConnectionHdl hdl);
    static void invokeSendAll(WebSocketServer& server,
                              const std::vector<OutboundMessage>& messages);
};

// A handle that stays valid while `alive` is held.
ConnectionHdl makeTestHdl(std::shared_ptr<void>& alive);

#endif
