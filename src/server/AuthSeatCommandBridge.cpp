#include "server/AuthSeatCommandBridge.h"

#include "protocol/StateSerializer.h"
#include "server/redis/RoomPubSubChannels.h"
#include "server/redis/RoomPubSubEnvelopes.h"
#include "util/Logger.h"

#include <utility>

AuthSeatCommandBridge::AuthSeatCommandBridge(IMessagePublisher& publisher,
                                             const std::string& redisUrl,
                                             RoomManager& rooms, PostFn post,
                                             Logger* logger)
    : publisher_(publisher),
      subscriber_(redisUrl),
      rooms_(rooms),
      post_(std::move(post)),
      logger_(logger) {}

AuthSeatCommandBridge::~AuthSeatCommandBridge() {
    stop();
}

void AuthSeatCommandBridge::start() {
    if (started_) {
        return;
    }
    subscriber_.psubscribe(roomCommandSubscribePattern());
    started_ = true;
    thread_ = std::thread([this] {
        try {
            subscriber_.run([this](const std::string& channel,
                                   const std::string& payload) {
                onRawMessage(channel, payload);
            });
        } catch (const std::exception& ex) {
            if (logger_ != nullptr) {
                logger_->log(LogLevel::Error, "AuthSeatRelay",
                             std::string("subscriber stopped: ") + ex.what());
            }
        }
    });
}

void AuthSeatCommandBridge::stop() {
    subscriber_.requestStop();
    if (thread_.joinable()) {
        thread_.join();
    }
    started_ = false;
}

void AuthSeatCommandBridge::publishRoomUpdates(
    const std::string& roomId, const std::vector<OutboundMessage>& messages) {
    if (roomId.empty() || messages.empty()) {
        return;
    }
    RoomUpdatesEnvelope envelope;
    envelope.roomId = roomId;
    envelope.payloads = messages;
    publisher_.publish(roomUpdatesChannel(roomId),
                       serializeRoomUpdatesEnvelope(envelope));
}

void AuthSeatCommandBridge::onRawMessage(const std::string& channel,
                                         const std::string& payload) {
    if (isRoomUpdatesChannel(channel)) {
        return;
    }
    if (!post_) {
        handleSeatCommand(channel, payload);
        return;
    }
    post_([this, channel, payload] { handleSeatCommand(channel, payload); });
}

void AuthSeatCommandBridge::handleSeatCommand(const std::string& channel,
                                              const std::string& payload) {
    const auto roomIdOpt = parseRoomIdFromCommandChannel(channel);
    if (!roomIdOpt.has_value()) {
        return;
    }
    const auto envelope = parseSeatCommandEnvelope(payload);
    if (!envelope.has_value()) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "AuthSeatRelay",
                         "ignored malformed seat_command on " + channel);
        }
        return;
    }
    if (envelope->roomId != *roomIdOpt) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "AuthSeatRelay",
                         "seat_command roomId mismatch vs channel");
        }
        return;
    }

    const RoomCommandResult result = rooms_.handleSeatedCommandByUserId(
        envelope->roomId, envelope->userId, envelope->wire);
    if (!result.errorReason.empty()) {
        OutboundMessage err;
        err.userId = envelope->userId;
        err.payload = protocol::serializeErrorJson(result.errorReason);
        publishRoomUpdates(envelope->roomId, {err});
        return;
    }
    publishRoomUpdates(envelope->roomId, result.messages);
}
