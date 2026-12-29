#include "server/EdgeInboxBridge.h"

#include "server/redis/RoomPubSubChannels.h"
#include "util/Logger.h"

#include <utility>

EdgeInboxBridge::EdgeInboxBridge(const std::string& redisUrl,
                                 ConnectionRegistry& registry,
                                 std::string edgeContainerId, PostFn post,
                                 SendFn send, Logger* logger)
    : subscriber_(redisUrl),
      registry_(registry),
      edgeContainerId_(std::move(edgeContainerId)),
      post_(std::move(post)),
      send_(std::move(send)),
      logger_(logger) {}

EdgeInboxBridge::~EdgeInboxBridge() {
    stop();
}

void EdgeInboxBridge::start() {
    if (started_ || edgeContainerId_.empty()) {
        return;
    }
    subscriber_.subscribe(edgeInboxChannel(edgeContainerId_));
    started_ = true;
    thread_ = std::thread([this] {
        try {
            subscriber_.run([this](const std::string& channel,
                                   const std::string& payload) {
                onRawMessage(channel, payload);
            });
        } catch (const std::exception& ex) {
            if (logger_ != nullptr) {
                logger_->log(LogLevel::Error, "EdgeInbox",
                             std::string("subscriber stopped: ") + ex.what());
            }
        }
    });
}

void EdgeInboxBridge::stop() {
    subscriber_.requestStop();
    if (thread_.joinable()) {
        thread_.join();
    }
    started_ = false;
}

void EdgeInboxBridge::onRawMessage(const std::string& /*channel*/,
                                   const std::string& payload) {
    const auto envelope = parseEdgeInboxEnvelope(payload);
    if (!envelope.has_value()) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "EdgeInbox",
                         "ignored malformed edge inbox payload");
        }
        return;
    }
    if (!post_) {
        handleEnvelope(*envelope);
        return;
    }
    post_([this, env = *envelope] { handleEnvelope(env); });
}

void EdgeInboxBridge::handleEnvelope(const EdgeInboxEnvelope& envelope) {
    for (const EdgeClientDirective& directive : envelope.directives) {
        applyDirective(directive);
    }
}

void EdgeInboxBridge::applyDirective(const EdgeClientDirective& directive) {
    const auto hdl = registry_.hdlForUserId(directive.userId);
    if (!hdl) {
        return;
    }
    ClientConn* client = registry_.getClient(*hdl);
    if (client == nullptr) {
        return;
    }

    if (directive.setState == "authenticated") {
        registry_.setAuthenticated(*hdl, client->username, client->rating,
                                   client->userId);
    } else if (directive.setState == "queued") {
        registry_.setQueued(*hdl);
    } else if (directive.setState == "waiting") {
        registry_.setWaitingInRoom(*hdl, directive.roomCode);
    } else if (directive.setState == "seated") {
        if (client->state == ClientState::PendingAuth ||
            client->username.empty()) {
            // Rebind path may arrive before local AUTH finished naming — keep ids.
        }
        if (client->state == ClientState::PendingAuth) {
            registry_.setAuthenticated(*hdl, client->username.empty()
                                                 ? "player"
                                                 : client->username,
                                       client->rating, client->userId);
        }
        registry_.setSeated(*hdl, directive.matchId, directive.color);
        if (directive.setRoomBound) {
            if (directive.roomBound) {
                registry_.setRoomBound(*hdl, directive.boundRoomId);
            } else {
                registry_.clearRoomBound(*hdl);
            }
        }
    } else if (directive.setState == "viewer") {
        registry_.setViewer(*hdl, client->username, client->rating,
                            directive.matchId);
    } else if (directive.setState == "clear_seat") {
        registry_.clearSeat(*hdl);
    } else if (directive.setState == "rebind_miss") {
        // Auth found no soft-disconnect seat; Edge continues normal AUTH.
        (void)directive;
    }

    if (send_) {
        for (const std::string& body : directive.messages) {
            if (directive.setState == "rebind_miss") {
                continue;
            }
            send_(directive.userId, body);
        }
    }
}

bool publishAuthInbox(IMessagePublisher& publisher, const std::string& authContainerId,
                      const AuthInboxEnvelope& envelope) {
    if (authContainerId.empty()) {
        return false;
    }
    try {
        publisher.publish(authInboxChannel(authContainerId),
                      serializeAuthInboxEnvelope(envelope));
        return true;
    } catch (...) {
        return false;
    }
}
