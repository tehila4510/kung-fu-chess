#include "server/EdgeRoomUpdateBridge.h"

#include "server/redis/RoomPubSubChannels.h"
#include "server/redis/RoomPubSubEnvelopes.h"
#include "util/Logger.h"

#include <utility>

EdgeRoomUpdateBridge::EdgeRoomUpdateBridge(const std::string& redisUrl,
                                           PostFn post, DeliverFn deliver,
                                           Logger* logger)
    : subscriber_(redisUrl),
      post_(std::move(post)),
      deliver_(std::move(deliver)),
      logger_(logger) {}

EdgeRoomUpdateBridge::~EdgeRoomUpdateBridge() {
    stop();
}

void EdgeRoomUpdateBridge::start() {
    if (started_) {
        return;
    }
    subscriber_.psubscribe(roomUpdatesSubscribePattern());
    started_ = true;
    thread_ = std::thread([this] {
        try {
            subscriber_.run([this](const std::string& channel,
                                   const std::string& payload) {
                onRawMessage(channel, payload);
            });
        } catch (const std::exception& ex) {
            if (logger_ != nullptr) {
                logger_->log(LogLevel::Error, "EdgeRoomUpdates",
                             std::string("subscriber stopped: ") + ex.what());
            }
        }
    });
}

void EdgeRoomUpdateBridge::stop() {
    subscriber_.requestStop();
    if (thread_.joinable()) {
        thread_.join();
    }
    started_ = false;
}

void EdgeRoomUpdateBridge::onRawMessage(const std::string& channel,
                                        const std::string& payload) {
    if (!post_) {
        handleUpdates(channel, payload);
        return;
    }
    post_([this, channel, payload] { handleUpdates(channel, payload); });
}

void EdgeRoomUpdateBridge::handleUpdates(const std::string& channel,
                                         const std::string& payload) {
    if (!parseRoomIdFromUpdatesChannel(channel).has_value()) {
        return;
    }
    const auto envelope = parseRoomUpdatesEnvelope(payload);
    if (!envelope.has_value()) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "EdgeRoomUpdates",
                         "ignored malformed room updates on " + channel);
        }
        return;
    }
    if (!deliver_ || envelope->payloads.empty()) {
        return;
    }
    deliver_(envelope->payloads);
}
