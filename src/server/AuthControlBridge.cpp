#include "server/AuthControlBridge.h"

#include "protocol/StateSerializer.h"
#include "server/redis/RoomPubSubChannels.h"
#include "server/redis/RoomPubSubEnvelopes.h"
#include "util/Logger.h"

#include <chrono>
#include <utility>

AuthControlBridge::AuthControlBridge(
    IMessagePublisher& publisher, const std::string& redisUrl, IRoutingStore& routing,
    MatchCoordinator& matchCoordinator, RoomManager& rooms,
    std::string authContainerId, PostFn post, Logger* logger)
    : publisher_(publisher),
      subscriber_(redisUrl),
      routing_(routing),
      matchCoordinator_(matchCoordinator),
      rooms_(rooms),
      authContainerId_(std::move(authContainerId)),
      post_(std::move(post)),
      logger_(logger) {}

AuthControlBridge::~AuthControlBridge() {
    stop();
}

void AuthControlBridge::start() {
    if (started_ || authContainerId_.empty()) {
        return;
    }
    subscriber_.subscribe(authInboxChannel(authContainerId_));
    started_ = true;
    thread_ = std::thread([this] {
        try {
            subscriber_.run([this](const std::string& channel,
                                   const std::string& payload) {
                onRawMessage(channel, payload);
            });
        } catch (const std::exception& ex) {
            if (logger_ != nullptr) {
                logger_->log(LogLevel::Error, "AuthControl",
                             std::string("subscriber stopped: ") + ex.what());
            }
        }
    });
}

void AuthControlBridge::stop() {
    subscriber_.requestStop();
    if (thread_.joinable()) {
        thread_.join();
    }
    started_ = false;
}

void AuthControlBridge::onRawMessage(const std::string& /*channel*/,
                                     const std::string& payload) {
    const auto envelope = parseAuthInboxEnvelope(payload);
    if (!envelope.has_value()) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "AuthControl",
                         "ignored malformed auth inbox payload");
        }
        return;
    }
    if (!post_) {
        handleEnvelope(*envelope);
        return;
    }
    post_([this, env = *envelope] { handleEnvelope(env); });
}

void AuthControlBridge::publishToUserEdge(std::int64_t userId,
                                          EdgeClientDirective directive) {
    if (userId <= 0) {
        return;
    }
    directive.userId = userId;
    const auto edgeId = routing_.getUserEdge(userId);
    if (!edgeId.has_value() || edgeId->empty()) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "AuthControl",
                         "no edge route for userId=" + std::to_string(userId));
        }
        return;
    }
    EdgeInboxEnvelope out;
    out.directives.push_back(std::move(directive));
    try {
        publisher_.publish(edgeInboxChannel(*edgeId),
                           serializeEdgeInboxEnvelope(out));
    } catch (const std::exception& ex) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "AuthControl",
                         std::string("edge inbox publish failed: ") + ex.what());
        }
    }
}

void AuthControlBridge::publishMessagesGrouped(
    const std::vector<OutboundMessage>& messages,
    const std::unordered_map<std::int64_t, EdgeClientDirective>& stateByUser) {
    std::unordered_map<std::int64_t, EdgeClientDirective> byUser = stateByUser;
    for (const OutboundMessage& msg : messages) {
        if (msg.userId <= 0 || msg.payload.empty()) {
            continue;
        }
        auto& d = byUser[msg.userId];
        d.userId = msg.userId;
        d.messages.push_back(msg.payload);
    }
    for (auto& entry : byUser) {
        if (entry.second.messages.empty() && entry.second.setState.empty()) {
            continue;
        }
        publishToUserEdge(entry.first, std::move(entry.second));
    }
}

void AuthControlBridge::publishMatchNotFound(std::int64_t userId) {
    playProfiles_.erase(userId);
    EdgeClientDirective d;
    d.setState = "authenticated";
    d.messages.push_back(protocol::serializeErrorJson("match_not_found"));
    publishToUserEdge(userId, std::move(d));
}

void AuthControlBridge::publishRoomUpdates(
    const std::string& roomId, const std::vector<OutboundMessage>& messages) {
    if (roomId.empty() || messages.empty()) {
        return;
    }
    RoomUpdatesEnvelope envelope;
    envelope.roomId = roomId;
    envelope.payloads = messages;
    try {
        publisher_.publish(roomUpdatesChannel(roomId),
                           serializeRoomUpdatesEnvelope(envelope));
    } catch (const std::exception& ex) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "AuthControl",
                         std::string("room updates publish failed: ") +
                             ex.what());
        }
    }
}

void AuthControlBridge::rememberPlayProfile(const AuthInboxEnvelope& envelope) {
    QueuedPlayerProfile profile;
    profile.username = envelope.username;
    profile.rating = envelope.rating;
    playProfiles_[envelope.userId] = profile;
}

SeatPlayerInfo AuthControlBridge::profileOrUnknown(std::int64_t userId) const {
    SeatPlayerInfo info;
    info.userId = userId;
    const auto it = playProfiles_.find(userId);
    if (it != playProfiles_.end()) {
        info.username = it->second.username;
        info.rating = it->second.rating;
        return info;
    }
    info.username = "player";
    info.rating = 1200;
    return info;
}

void AuthControlBridge::deliverRoomCommand(
    const RoomCommandResult& result, std::int64_t actorUserId,
    const EdgeClientDirective& actorState) {
    if (!result.errorReason.empty()) {
        EdgeClientDirective d = actorState;
        d.setState = "authenticated";
        d.messages = {protocol::serializeErrorJson(result.errorReason)};
        publishToUserEdge(actorUserId, std::move(d));
        return;
    }
    std::unordered_map<std::int64_t, EdgeClientDirective> states;
    states[actorUserId] = actorState;
    publishMessagesGrouped(result.messages, states);
}

void AuthControlBridge::handleEnvelope(const AuthInboxEnvelope& envelope) {
    if (envelope.type == "play") {
        handlePlay(envelope);
    } else if (envelope.type == "create_room") {
        handleCreateRoom(envelope);
    } else if (envelope.type == "join_room") {
        handleJoinRoom(envelope);
    } else if (envelope.type == "leave_room") {
        handleLeaveRoom(envelope);
    } else if (envelope.type == "disconnect") {
        handleDisconnect(envelope);
    } else if (envelope.type == "rebind") {
        handleRebind(envelope);
    } else if (envelope.type == "resign") {
        handleResign(envelope);
    }
}

void AuthControlBridge::handlePlay(const AuthInboxEnvelope& envelope) {
    rememberPlayProfile(envelope);
    const MatchPlayResult play =
        matchCoordinator_.playForUser(envelope.userId, envelope.rating);
    if (play.kind == MatchPlayResult::Kind::Rejected) {
        playProfiles_.erase(envelope.userId);
        EdgeClientDirective d;
        d.setState = "authenticated";
        d.messages.push_back(protocol::serializeErrorJson(
            play.rejectReason.empty() ? "not_authenticated"
                                      : play.rejectReason));
        publishToUserEdge(envelope.userId, std::move(d));
        return;
    }
    if (play.kind == MatchPlayResult::Kind::Searching) {
        EdgeClientDirective d;
        d.setState = "queued";
        d.messages.push_back(protocol::serializeSearchingJson());
        publishToUserEdge(envelope.userId, std::move(d));
        return;
    }

    const SeatPlayerInfo white = profileOrUnknown(play.whiteUserId);
    const SeatPlayerInfo black = profileOrUnknown(play.blackUserId);
    playProfiles_.erase(play.whiteUserId);
    playProfiles_.erase(play.blackUserId);

    const auto messages =
        rooms_.createMatchForUsers(white, black, true, false);
    if (messages.empty()) {
        EdgeClientDirective d;
        d.setState = "authenticated";
        d.messages.push_back(protocol::serializeErrorJson("match_gone"));
        publishToUserEdge(play.whiteUserId, d);
        publishToUserEdge(play.blackUserId, std::move(d));
        return;
    }

    int matchId = -1;
    std::string roomId;
    try {
        for (const OutboundMessage& msg : messages) {
            if (msg.payload.find("welcome") == std::string::npos) {
                continue;
            }
            const auto pos = msg.payload.find("\"roomId\"");
            if (pos == std::string::npos) {
                continue;
            }
            const auto colon = msg.payload.find(':', pos);
            const auto q1 = msg.payload.find('"', colon + 1);
            const auto q2 = msg.payload.find('"', q1 + 1);
            if (q1 == std::string::npos || q2 == std::string::npos) {
                continue;
            }
            roomId = msg.payload.substr(q1 + 1, q2 - q1 - 1);
            matchId = std::stoi(roomId);
            break;
        }
    } catch (...) {
        matchId = -1;
    }

    std::unordered_map<std::int64_t, EdgeClientDirective> states;
    EdgeClientDirective whiteDir;
    whiteDir.setState = "seated";
    whiteDir.matchId = matchId;
    whiteDir.color = 'W';
    whiteDir.setRoomBound = true;
    whiteDir.roomBound = false;
    whiteDir.boundRoomId = roomId;
    states[play.whiteUserId] = whiteDir;

    EdgeClientDirective blackDir = whiteDir;
    blackDir.color = 'B';
    states[play.blackUserId] = blackDir;

    publishMessagesGrouped(messages, states);
}

void AuthControlBridge::handleCreateRoom(const AuthInboxEnvelope& envelope) {
    SeatPlayerInfo host{envelope.userId, envelope.username, envelope.rating};
    const RoomCommandResult result =
        rooms_.createWaitingRoomForUser(host, envelope.code, false);
    EdgeClientDirective actor;
    actor.setState = "waiting";
    if (!result.errorReason.empty()) {
        deliverRoomCommand(result, envelope.userId, actor);
        return;
    }
    // Extract generated code from waiting payload if needed.
    for (const OutboundMessage& msg : result.messages) {
        const auto pos = msg.payload.find("\"code\"");
        if (pos == std::string::npos) {
            continue;
        }
        const auto colon = msg.payload.find(':', pos);
        const auto q1 = msg.payload.find('"', colon + 1);
        const auto q2 = msg.payload.find('"', q1 + 1);
        if (q1 != std::string::npos && q2 != std::string::npos) {
            actor.roomCode = msg.payload.substr(q1 + 1, q2 - q1 - 1);
            break;
        }
    }
    deliverRoomCommand(result, envelope.userId, actor);
}

void AuthControlBridge::handleJoinRoom(const AuthInboxEnvelope& envelope) {
    SeatPlayerInfo joiner{envelope.userId, envelope.username, envelope.rating};
    const RoomCommandResult result =
        rooms_.joinWaitingRoomForUser(joiner, envelope.code, false);
    EdgeClientDirective actor;
    if (!result.errorReason.empty()) {
        actor.setState = "authenticated";
        deliverRoomCommand(result, envelope.userId, actor);
        return;
    }

    // Join may seat two players or add viewer — detect via messages types.
    bool looksLikeSpectate = false;
    for (const OutboundMessage& msg : result.messages) {
        if (msg.payload.find("spectate") != std::string::npos) {
            looksLikeSpectate = true;
            break;
        }
    }

    std::unordered_map<std::int64_t, EdgeClientDirective> states;
    if (looksLikeSpectate) {
        actor.setState = "viewer";
        actor.roomCode = envelope.code;
        // matchId from welcome if present
        states[envelope.userId] = actor;
    } else {
        // Private match start: both seats auto-bound.
        for (const OutboundMessage& msg : result.messages) {
            auto& d = states[msg.userId];
            d.userId = msg.userId;
            d.setState = "seated";
            d.setRoomBound = true;
            d.roomBound = true;
        }
        try {
            for (const OutboundMessage& msg : result.messages) {
                if (msg.payload.find("welcome") == std::string::npos) {
                    continue;
                }
                const auto pos = msg.payload.find("\"roomId\"");
                if (pos == std::string::npos) {
                    continue;
                }
                const auto colon = msg.payload.find(':', pos);
                const auto q1 = msg.payload.find('"', colon + 1);
                const auto q2 = msg.payload.find('"', q1 + 1);
                if (q1 == std::string::npos || q2 == std::string::npos) {
                    continue;
                }
                const std::string roomId =
                    msg.payload.substr(q1 + 1, q2 - q1 - 1);
                const int matchId = std::stoi(roomId);
                for (auto& entry : states) {
                    entry.second.matchId = matchId;
                    entry.second.boundRoomId = roomId;
                    entry.second.color =
                        (entry.first == envelope.userId) ? 'B' : 'W';
                }
                break;
            }
        } catch (...) {
        }
    }
    publishMessagesGrouped(result.messages, states);
}

void AuthControlBridge::handleLeaveRoom(const AuthInboxEnvelope& envelope) {
    // Waiting cancel, spectator leave, or seated resign — Auth tries in order.
    RoomCommandResult cancel =
        rooms_.cancelWaitingRoomForUser(envelope.userId, false);
    if (cancel.errorReason.empty()) {
        EdgeClientDirective d;
        d.setState = "authenticated";
        deliverRoomCommand(cancel, envelope.userId, d);
        return;
    }

    const RoomCommandResult resigned = rooms_.resignSeatByUserId(envelope.userId);
    if (resigned.errorReason.empty()) {
        std::unordered_map<std::int64_t, EdgeClientDirective> states;
        EdgeClientDirective clear;
        clear.setState = "clear_seat";
        states[envelope.userId] = clear;
        // Opponent/spectators get payloads via room updates + edge deliver.
        publishMessagesGrouped(resigned.messages, states);
        if (!envelope.roomId.empty()) {
            publishRoomUpdates(envelope.roomId, resigned.messages);
        }
        return;
    }

    EdgeClientDirective d;
    d.setState = "authenticated";
    d.messages.push_back(protocol::serializeErrorJson("not_seated"));
    publishToUserEdge(envelope.userId, std::move(d));
}

void AuthControlBridge::handleDisconnect(const AuthInboxEnvelope& envelope) {
    matchCoordinator_.removeFromQueue(envelope.userId);
    playProfiles_.erase(envelope.userId);

    if (envelope.roomId.empty()) {
        rooms_.cancelWaitingRoomForUser(envelope.userId, false);
        return;
    }

    int matchId = 0;
    try {
        matchId = std::stoi(envelope.roomId);
    } catch (...) {
        return;
    }
    const auto outcome = rooms_.markSeatDisconnectedByUserId(
        matchId, envelope.userId, std::chrono::steady_clock::now());
    if (!outcome.messages.empty()) {
        publishRoomUpdates(envelope.roomId, outcome.messages);
        publishMessagesGrouped(outcome.messages, {});
    }
}

void AuthControlBridge::handleRebind(const AuthInboxEnvelope& envelope) {
    const RebindOutcome rebind = rooms_.tryRebindByUserId(
        envelope.username, envelope.rating, envelope.userId);
    if (!rebind.ok) {
        EdgeClientDirective d;
        d.messages.push_back(
            protocol::serializeErrorJson("already_connected"));
        // Edge will treat as normal auth if it also checks local;
        // signal no-rebind with empty setState and special? Use type via message.
        // Protocol: Edge tries rebind first; if Auth says no, Edge continues AUTH.
        d.setState = "rebind_miss";
        publishToUserEdge(envelope.userId, std::move(d));
        return;
    }

    EdgeClientDirective d;
    d.setState = "seated";
    d.matchId = rebind.matchId;
    d.color = rebind.color;
    d.setRoomBound = true;
    d.roomBound = rebind.roomBound;
    d.boundRoomId = rebind.boundRoomId;
    std::unordered_map<std::int64_t, EdgeClientDirective> states;
    states[envelope.userId] = d;
    // Opponent reconnect notice may be in messages.
    publishMessagesGrouped(rebind.messages, states);
    if (rebind.matchId >= 0) {
        publishRoomUpdates(std::to_string(rebind.matchId), rebind.messages);
    }
}

void AuthControlBridge::handleResign(const AuthInboxEnvelope& envelope) {
    const RoomCommandResult resigned =
        rooms_.resignSeatByUserId(envelope.userId);
    EdgeClientDirective clear;
    clear.setState = "clear_seat";
    if (!resigned.errorReason.empty()) {
        clear.setState = "";
        clear.messages = {protocol::serializeErrorJson(resigned.errorReason)};
        publishToUserEdge(envelope.userId, std::move(clear));
        return;
    }
    std::unordered_map<std::int64_t, EdgeClientDirective> states;
    states[envelope.userId] = clear;
    publishMessagesGrouped(resigned.messages, states);
    if (!envelope.roomId.empty()) {
        publishRoomUpdates(envelope.roomId, resigned.messages);
    }
}
