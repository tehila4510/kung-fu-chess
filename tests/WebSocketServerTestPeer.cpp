#include "WebSocketServerTestPeer.h"

#include <websocketpp/frame.hpp>
#include <websocketpp/message_buffer/alloc.hpp>

namespace {

using MessageType = websocketpp::config::asio::message_type;
using MsgManager = websocketpp::config::asio::con_msg_manager_type;

WsServer::message_ptr makeMessage(const std::string& payload) {
    const MsgManager::ptr manager = websocketpp::lib::make_shared<MsgManager>();
    WsServer::message_ptr msg = manager->get_message(
        websocketpp::frame::opcode::text, payload.size());
    msg->set_payload(payload);
    return msg;
}

}  // namespace

ConnectionRegistry& WebSocketServerTestPeer::registry(WebSocketServer& server) {
    return server.registry_;
}

void WebSocketServerTestPeer::setAuthContainerId(WebSocketServer& server,
                                                 const std::string& id) {
    server.authContainerId_ = id;
}

bool WebSocketServerTestPeer::invokePublishControl(
    WebSocketServer& server, const AuthInboxEnvelope& envelope) {
    return server.publishControl(envelope);
}

void WebSocketServerTestPeer::setRole(WebSocketServer& server,
                                      ServerRole role) {
    server.role_ = role;
    server.buildRoleStrategies();
}

void WebSocketServerTestPeer::invokeTickWithDueReport(WebSocketServer& server) {
    server.trafficReporter_ = std::make_unique<TrafficReporter>(
        server.traffic_, server.logger_, 1,
        std::chrono::steady_clock::now() - std::chrono::seconds(1));
    server.traffic_.recordClientIn("x");
    server.running_ = true;
    server.onTick(asio::error_code());
    server.running_ = false;
}

std::size_t WebSocketServerTestPeer::reportCount(const WebSocketServer& server) {
    return server.trafficReporter_->reportCount();
}

TrafficSnapshot WebSocketServerTestPeer::traffic(const WebSocketServer& server) {
    return server.traffic_.snapshot();
}

void WebSocketServerTestPeer::invokeOnMessage(WebSocketServer& server,
                                              ConnectionHdl hdl,
                                              const std::string& payload) {
    server.onMessage(hdl, makeMessage(payload));
}

void WebSocketServerTestPeer::invokeOnClose(WebSocketServer& server,
                                            ConnectionHdl hdl) {
    server.onClose(hdl);
}

void WebSocketServerTestPeer::invokeSendAll(
    WebSocketServer& server, const std::vector<OutboundMessage>& messages) {
    server.notifier_->sendAll(messages);
}

ConnectionHdl makeTestHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}
