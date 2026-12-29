#ifndef WEB_SOCKETPP_TRANSPORT_H
#define WEB_SOCKETPP_TRANSPORT_H

#ifndef ASIO_STANDALONE
#define ASIO_STANDALONE
#endif
#ifndef _WEBSOCKETPP_CPP11_STL_
#define _WEBSOCKETPP_CPP11_STL_
#endif
#ifndef _WEBSOCKETPP_CPP11_THREAD_
#define _WEBSOCKETPP_CPP11_THREAD_
#endif

#include "server/IClientTransport.h"
#include "util/Logger.h"

#include <websocketpp/config/asio_no_tls.hpp>
#include <websocketpp/server.hpp>

using WsServer = websocketpp::server<websocketpp::config::asio>;

// Sends text frames through a websocketpp server. Failures are logged here.
class WebSocketppTransport : public IClientTransport {
    WsServer& server_;
    Logger& logger_;
    const bool& running_;

public:
    WebSocketppTransport(WsServer& server, Logger& logger, const bool& running);
    bool send(ConnectionHdl hdl, const std::string& payload) override;
};

#endif
