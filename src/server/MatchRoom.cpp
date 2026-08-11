#include "server/MatchRoom.h"

#include "util/Env.h"

namespace {

bool sameConnection(ConnectionHdl a, ConnectionHdl b) {
    return !a.owner_before(b) && !b.owner_before(a);
}

}  // namespace

int MatchRoom::reconnectTimeoutMs() {
    return envOrInt("RECONNECT_TIMEOUT_MS", kDefaultReconnectTimeoutMs);
}

MatchRoom::MatchRoom(int matchId, UserService& users, MoveLogSubscriber* moveLog,
                     SoundSubscriber* sound, Logger* logger)
    : matchId_(matchId),
      rating_(users, logger),
      moveLog_(moveLog),
      sound_(sound) {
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

void MatchRoom::setSessionTicketsRequired(bool required) {
    sessionTicketsRequired_ = required;
}

bool MatchRoom::sessionTicketsRequired() const {
    return sessionTicketsRequired_;
}

void MatchRoom::seatPlayers(ConnectionHdl white, const std::string& whiteUser,
                            std::int64_t whiteUserId, int whiteRating,
                            ConnectionHdl black, const std::string& blackUser,
                            std::int64_t blackUserId, int blackRating) {
    white_ = white;
    black_ = black;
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

ConnectionHdl MatchRoom::whiteHdl() const {
    return white_;
}

ConnectionHdl MatchRoom::blackHdl() const {
    return black_;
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

int MatchRoom::whiteRating() const {
    return whiteRating_;
}

int MatchRoom::blackRating() const {
    return blackRating_;
}

void MatchRoom::addSpectator(ConnectionHdl hdl) {
    for (const ConnectionHdl& existing : spectators_) {
        if (sameConnection(existing, hdl)) {
            return;
        }
    }
    spectators_.push_back(hdl);
}

bool MatchRoom::removeSpectator(ConnectionHdl hdl) {
    for (auto it = spectators_.begin(); it != spectators_.end(); ++it) {
        if (sameConnection(*it, hdl)) {
            spectators_.erase(it);
            return true;
        }
    }
    return false;
}

void MatchRoom::clearSpectators() {
    spectators_.clear();
}

const std::vector<ConnectionHdl>& MatchRoom::spectators() const {
    return spectators_;
}

bool MatchRoom::hasSeatAwaitingReconnect() const {
    return whiteDeadline_.has_value() || blackDeadline_.has_value();
}

MarkDisconnectResult MatchRoom::markDisconnected(ConnectionHdl hdl,
                                                 TimePoint now) {
    const TimePoint deadline =
        now + std::chrono::milliseconds(reconnectTimeoutMs());

    if (whiteConnected_ && sameConnection(white_, hdl)) {
        whiteConnected_ = false;
        white_ = ConnectionHdl{};
        whiteDeadline_ = deadline;
        lastAnnouncedSeconds_ = -1;
        if (blackDeadline_.has_value()) {
            return MarkDisconnectResult::DoubleDisconnect;
        }
        return MarkDisconnectResult::SoftMarked;
    }

    if (blackConnected_ && sameConnection(black_, hdl)) {
        blackConnected_ = false;
        black_ = ConnectionHdl{};
        blackDeadline_ = deadline;
        lastAnnouncedSeconds_ = -1;
        if (whiteDeadline_.has_value()) {
            return MarkDisconnectResult::DoubleDisconnect;
        }
        return MarkDisconnectResult::SoftMarked;
    }

    return MarkDisconnectResult::NotASeat;
}

SeatRebindInfo MatchRoom::tryRebindSeat(std::int64_t userId, ConnectionHdl newHdl,
                                        TimePoint now) {
    SeatRebindInfo info;
    if (userId <= 0) {
        return info;
    }

    if (whiteDeadline_.has_value() && whiteUserId_ == userId) {
        if (now >= *whiteDeadline_) {
            return info;
        }
        white_ = newHdl;
        whiteConnected_ = true;
        whiteDeadline_.reset();
        lastAnnouncedSeconds_ = -1;
        info.ok = true;
        info.color = 'W';
        if (blackConnected_) {
            info.hasOpponent = true;
            info.opponentHdl = black_;
        }
        return info;
    }

    if (blackDeadline_.has_value() && blackUserId_ == userId) {
        if (now >= *blackDeadline_) {
            return info;
        }
        black_ = newHdl;
        blackConnected_ = true;
        blackDeadline_.reset();
        lastAnnouncedSeconds_ = -1;
        info.ok = true;
        info.color = 'B';
        if (whiteConnected_) {
            info.hasOpponent = true;
            info.opponentHdl = white_;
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

ConnectionHdl MatchRoom::remainingConnectedHdl() const {
    if (whiteConnected_ && !blackConnected_) {
        return white_;
    }
    if (blackConnected_ && !whiteConnected_) {
        return black_;
    }
    return ConnectionHdl{};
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
