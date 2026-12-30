#include "server/MatchRoom.h"

#include "util/Env.h"

int MatchRoom::reconnectTimeoutMs() {
    return envOrInt("RECONNECT_TIMEOUT_MS", kDefaultReconnectTimeoutMs);
}

int MatchRoom::stateResyncMs() {
    return envOrInt("STATE_RESYNC_MS", kDefaultStateResyncMs);
}

MatchRoom::MatchRoom(int matchId, UserService& users, MoveLogSubscriber* moveLog,
                     SoundSubscriber* sound, Logger* logger)
    : matchId_(matchId),
      rating_(users, logger),
      moveLog_(moveLog),
      sound_(sound) {
    const TimePoint created = std::chrono::steady_clock::now();
    clock_.elapsedMs(created);
    lastStateSent_ = created;
    if (moveLog_ != nullptr) {
        session_.bus().subscribe(moveLog_);
    }
    if (sound_ != nullptr) {
        session_.bus().subscribe(sound_);
    }
    session_.bus().subscribe(&rating_);
}

MatchRoom::~MatchRoom() {
    session_.bus().unsubscribe(&rating_);
    if (sound_ != nullptr) {
        session_.bus().unsubscribe(sound_);
    }
    if (moveLog_ != nullptr) {
        session_.bus().unsubscribe(moveLog_);
    }
}

int MatchRoom::matchId() const {
    return matchId_;
}

GameSession& MatchRoom::session() {
    return session_;
}

const GameSession& MatchRoom::session() const {
    return session_;
}

SessionResult MatchRoom::advanceTo(TimePoint now) {
    return session_.tick(clock_.elapsedMs(now));
}

bool MatchRoom::stateResyncDue(TimePoint now) const {
    return now - lastStateSent_ >= std::chrono::milliseconds(stateResyncMs());
}

void MatchRoom::markStateSent(TimePoint now) {
    lastStateSent_ = now;
}

void MatchRoom::setSessionTicketsRequired(bool required) {
    sessionTicketsRequired_ = required;
}

bool MatchRoom::sessionTicketsRequired() const {
    return sessionTicketsRequired_;
}

void MatchRoom::seatPlayers(const std::string& whiteUser, std::int64_t whiteUserId,
                            int whiteRating, const std::string& blackUser,
                            std::int64_t blackUserId, int blackRating) {
    whiteUser_ = whiteUser;
    blackUser_ = blackUser;
    whiteUserId_ = whiteUserId;
    blackUserId_ = blackUserId;
    whiteRating_ = whiteRating;
    blackRating_ = blackRating;
    whiteConnected_ = true;
    blackConnected_ = true;
    whiteDeadline_.reset();
    blackDeadline_.reset();
    lastAnnouncedSeconds_ = -1;
    rating_.setSeat('W', whiteUser);
    rating_.setSeat('B', blackUser);
}

bool MatchRoom::hasWhite() const {
    return !whiteUser_.empty();
}

bool MatchRoom::hasBlack() const {
    return !blackUser_.empty();
}

bool MatchRoom::isWhiteConnected() const {
    return whiteConnected_;
}

bool MatchRoom::isBlackConnected() const {
    return blackConnected_;
}

const std::string& MatchRoom::whiteUser() const {
    return whiteUser_;
}

const std::string& MatchRoom::blackUser() const {
    return blackUser_;
}

std::int64_t MatchRoom::whiteUserId() const {
    return whiteUserId_;
}

std::int64_t MatchRoom::blackUserId() const {
    return blackUserId_;
}

std::optional<char> MatchRoom::colorForUserId(std::int64_t userId) const {
    if (userId <= 0) {
        return std::nullopt;
    }
    if (whiteUserId_ == userId) {
        return 'W';
    }
    if (blackUserId_ == userId) {
        return 'B';
    }
    return std::nullopt;
}

int MatchRoom::whiteRating() const {
    return whiteRating_;
}

int MatchRoom::blackRating() const {
    return blackRating_;
}

void MatchRoom::addSpectator(std::int64_t userId) {
    if (userId <= 0) {
        return;
    }
    for (const std::int64_t existing : spectators_) {
        if (existing == userId) {
            return;
        }
    }
    spectators_.push_back(userId);
}

bool MatchRoom::removeSpectator(std::int64_t userId) {
    for (auto it = spectators_.begin(); it != spectators_.end(); ++it) {
        if (*it == userId) {
            spectators_.erase(it);
            return true;
        }
    }
    return false;
}

void MatchRoom::clearSpectators() {
    spectators_.clear();
}

const std::vector<std::int64_t>& MatchRoom::spectators() const {
    return spectators_;
}

bool MatchRoom::hasSeatAwaitingReconnect() const {
    return whiteDeadline_.has_value() || blackDeadline_.has_value();
}

MarkDisconnectResult MatchRoom::markDisconnected(std::int64_t userId,
                                                 TimePoint now) {
    if (userId <= 0) {
        return MarkDisconnectResult::NotASeat;
    }

    const TimePoint deadline =
        now + std::chrono::milliseconds(reconnectTimeoutMs());

    if (whiteConnected_ && whiteUserId_ == userId) {
        whiteConnected_ = false;
        whiteDeadline_ = deadline;
        lastAnnouncedSeconds_ = -1;
        if (blackDeadline_.has_value()) {
            return MarkDisconnectResult::DoubleDisconnect;
        }
        return MarkDisconnectResult::SoftMarked;
    }

    if (blackConnected_ && blackUserId_ == userId) {
        blackConnected_ = false;
        blackDeadline_ = deadline;
        lastAnnouncedSeconds_ = -1;
        if (whiteDeadline_.has_value()) {
            return MarkDisconnectResult::DoubleDisconnect;
        }
        return MarkDisconnectResult::SoftMarked;
    }

    return MarkDisconnectResult::NotASeat;
}

SeatRebindInfo MatchRoom::tryRebindSeat(std::int64_t userId, TimePoint now) {
    SeatRebindInfo info;
    if (userId <= 0) {
        return info;
    }

    if (whiteDeadline_.has_value() && whiteUserId_ == userId) {
        if (now >= *whiteDeadline_) {
            return info;
        }
        whiteConnected_ = true;
        whiteDeadline_.reset();
        lastAnnouncedSeconds_ = -1;
        info.ok = true;
        info.color = 'W';
        if (blackConnected_) {
            info.hasOpponent = true;
            info.opponentUserId = blackUserId_;
        }
        return info;
    }

    if (blackDeadline_.has_value() && blackUserId_ == userId) {
        if (now >= *blackDeadline_) {
            return info;
        }
        blackConnected_ = true;
        blackDeadline_.reset();
        lastAnnouncedSeconds_ = -1;
        info.ok = true;
        info.color = 'B';
        if (whiteConnected_) {
            info.hasOpponent = true;
            info.opponentUserId = whiteUserId_;
        }
        return info;
    }

    return info;
}

char MatchRoom::remainingConnectedColor() const {
    if (whiteConnected_ && !blackConnected_) {
        return 'W';
    }
    if (blackConnected_ && !whiteConnected_) {
        return 'B';
    }
    return '?';
}

std::int64_t MatchRoom::remainingConnectedUserId() const {
    if (whiteConnected_ && !blackConnected_) {
        return whiteUserId_;
    }
    if (blackConnected_ && !whiteConnected_) {
        return blackUserId_;
    }
    return 0;
}

bool MatchRoom::hasRemainingConnected() const {
    return remainingConnectedColor() != '?';
}

std::optional<int> MatchRoom::flooredSecondsRemaining(TimePoint now) const {
    std::optional<TimePoint> deadline;
    if (whiteDeadline_.has_value()) {
        deadline = whiteDeadline_;
    }
    if (blackDeadline_.has_value()) {
        if (!deadline.has_value() || *blackDeadline_ < *deadline) {
            deadline = blackDeadline_;
        }
    }
    if (!deadline.has_value()) {
        return std::nullopt;
    }
    if (now >= *deadline) {
        return 0;
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        *deadline - now)
                        .count();
    return static_cast<int>(ms / 1000);
}

bool MatchRoom::reconnectDeadlineExpired(TimePoint now) const {
    if (whiteDeadline_.has_value() && now >= *whiteDeadline_) {
        return true;
    }
    if (blackDeadline_.has_value() && now >= *blackDeadline_) {
        return true;
    }
    return false;
}

bool MatchRoom::takeCountdownAnnouncement(TimePoint now, int& outSeconds) {
    const std::optional<int> remaining = flooredSecondsRemaining(now);
    if (!remaining.has_value()) {
        return false;
    }
    if (*remaining == lastAnnouncedSeconds_) {
        return false;
    }
    lastAnnouncedSeconds_ = *remaining;
    outSeconds = *remaining;
    return true;
}

void MatchRoom::clearDisconnectDeadlines() {
    whiteDeadline_.reset();
    blackDeadline_.reset();
    lastAnnouncedSeconds_ = -1;
}
