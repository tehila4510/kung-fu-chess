#include "server/WebSocketppTransport.h"

#include <iostream>

WebSocketppTransport::WebSocketppTransport(WsServer& server, Logger& logger,
                                           const bool& running)
    : server_(server), logger_(logger), running_(running) {}

bool WebSocketppTransport::send(ConnectionHdl hdl, const std::string& payload) {
#ifdef KUNGFU_SERVER_TEST
    // Unit tests invoke handlers without a live accept loop and with fake
    // handles; skip the wire send and report it as not sent.
    if (!running_) {
        return false;
    }
#endif
    try {
        websocketpp::lib::error_code ec;
        server_.send(hdl, payload, websocketpp::frame::opcode::text, ec);
        if (ec) {
            logger_.log(LogLevel::Error, "Send", "send failed: " + ec.message(),
                        std::cerr);
            return false;
        }
        return true;
    } catch (const std::exception& ex) {
        logger_.log(LogLevel::Error, "Send",
                    std::string("send threw: ") + ex.what(), std::cerr);
    } catch (...) {
        logger_.log(LogLevel::Error, "Send", "send threw unknown exception",
                    std::cerr);
    }
    return false;
}
