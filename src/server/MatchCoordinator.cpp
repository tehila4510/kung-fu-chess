#include "server/MatchCoordinator.h"

MatchCoordinator::MatchCoordinator(ConnectionRegistry& registry,
                                   IMatchmakingQueue& queue)
    : registry_(registry), queue_(queue) {}

bool MatchCoordinator::isMatchable(IMatchmakingQueue::UserId userId) const {
    const auto hdl = registry_.hdlForUserId(userId);
    if (!hdl) {
        return false;
    }
    const ClientConn* client = registry_.getClient(*hdl);
    if (client == nullptr) {
        return false;
    }
    return client->state == ClientState::Queued;
}

void MatchCoordinator::reenqueueIfQueued(IMatchmakingQueue::UserId userId) {
    const auto hdl = registry_.hdlForUserId(userId);
    if (!hdl) {
        return;
    }
    const ClientConn* client = registry_.getClient(*hdl);
    if (client == nullptr || client->state != ClientState::Queued) {
        return;
    }
    queue_.enqueue(userId, client->rating, std::chrono::steady_clock::now());
}

void MatchCoordinator::removeFromQueue(IMatchmakingQueue::UserId userId) {
    if (userId > 0) {
        queue_.remove(userId);
    }
}

MatchPlayResult MatchCoordinator::playForUser(std::int64_t userId, int rating) {
    MatchPlayResult result;
    if (userId <= 0) {
        result.kind = MatchPlayResult::Kind::Rejected;
        result.rejectReason = "not_authenticated";
        return result;
    }

    queue_.enqueue(userId, rating, std::chrono::steady_clock::now());
    const auto matched = queue_.tryMatch(userId);
    if (!matched) {
        result.kind = MatchPlayResult::Kind::Searching;
        return result;
    }

    result.kind = MatchPlayResult::Kind::Matched;
    result.whiteUserId = matched->white;
    result.blackUserId = matched->black;
    const auto whiteHdl = registry_.hdlForUserId(matched->white);
    const auto blackHdl = registry_.hdlForUserId(matched->black);
    if (whiteHdl) {
        result.white = *whiteHdl;
    }
    if (blackHdl) {
        result.black = *blackHdl;
    }
    return result;
}

MatchPlayResult MatchCoordinator::play(ConnectionHdl hdl) {
    MatchPlayResult result;
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr) {
        result.kind = MatchPlayResult::Kind::Rejected;
        result.rejectReason = "not_authenticated";
        return result;
    }
    if (client->state == ClientState::Viewer) {
        result.kind = MatchPlayResult::Kind::Rejected;
        result.rejectReason = "viewer_cannot_play";
        return result;
    }
    if (client->state == ClientState::Queued) {
        result.kind = MatchPlayResult::Kind::Rejected;
        result.rejectReason = "already_searching";
        return result;
    }
    if (client->state != ClientState::Authenticated) {
        result.kind = MatchPlayResult::Kind::Rejected;
        result.rejectReason = "not_authenticated";
        return result;
    }
    if (client->userId <= 0) {
        result.kind = MatchPlayResult::Kind::Rejected;
        result.rejectReason = "not_authenticated";
        return result;
    }

    const IMatchmakingQueue::UserId userId = client->userId;
    const int rating = client->rating;
    registry_.setQueued(hdl);
    queue_.enqueue(userId, rating, std::chrono::steady_clock::now());

    const auto matched = queue_.tryMatch(userId);
    if (!matched) {
        result.kind = MatchPlayResult::Kind::Searching;
        return result;
    }

    const bool whiteOk = isMatchable(matched->white);
    const bool blackOk = isMatchable(matched->black);
    if (!whiteOk || !blackOk) {
        if (whiteOk) {
            reenqueueIfQueued(matched->white);
        }
        if (blackOk) {
            reenqueueIfQueued(matched->black);
        }
        result.kind = MatchPlayResult::Kind::Searching;
        return result;
    }

    const auto whiteHdl = registry_.hdlForUserId(matched->white);
    const auto blackHdl = registry_.hdlForUserId(matched->black);
    if (!whiteHdl || !blackHdl) {
        if (whiteHdl) {
            reenqueueIfQueued(matched->white);
        }
        if (blackHdl) {
            reenqueueIfQueued(matched->black);
        }
        result.kind = MatchPlayResult::Kind::Searching;
        return result;
    }

    result.kind = MatchPlayResult::Kind::Matched;
    result.white = *whiteHdl;
    result.black = *blackHdl;
    result.whiteUserId = matched->white;
    result.blackUserId = matched->black;
    return result;
}

std::vector<MatchExpireEvent> MatchCoordinator::expire(
    IMatchmakingQueue::TimePoint now) {
    std::vector<MatchExpireEvent> events;
    const std::vector<IMatchmakingQueue::UserId> expired = queue_.expire(now);
    for (IMatchmakingQueue::UserId userId : expired) {
        MatchExpireEvent event;
        event.userId = userId;
        const auto hdl = registry_.hdlForUserId(userId);
        if (hdl) {
            registry_.setAuthenticatedFromQueue(*hdl);
            event.hdl = *hdl;
        }
        events.push_back(event);
    }
    return events;
}
