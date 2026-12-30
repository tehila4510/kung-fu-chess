#ifndef MATCH_ROOM_H
#define MATCH_ROOM_H

#include "auth/UserService.h"
#include "bus/MoveLogSubscriber.h"
#include "bus/RatingSubscriber.h"
#include "bus/SoundSubscriber.h"
#include "server/GameSession.h"
#include "server/TickClock.h"

class Logger;

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

enum class MarkDisconnectResult {
    SoftMarked,
    DoubleDisconnect,
    NotASeat
};

struct SeatRebindInfo {
    bool ok = false;
    char color = '?';
    std::int64_t opponentUserId = 0;
    bool hasOpponent = false;
};

// One live match: owns GameSession + per-match RatingSubscriber.
// Seat/spectator identity is userId (not ConnectionHdl) for Edge/Auth split.
class MatchRoom {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    // Fallback when RECONNECT_TIMEOUT_MS unset.
    static constexpr int kDefaultReconnectTimeoutMs = 20000;

    static int reconnectTimeoutMs();

    // Fallback when STATE_RESYNC_MS unset.
    static constexpr int kDefaultStateResyncMs = 1000;

    // How often an unchanged state is sent again, to repair a lost message.
    static int stateResyncMs();

private:
    int matchId_ = 0;
    GameSession session_;
    // Time already applied to session_; starts when the room is created.
    TickClock clock_;
    // Last time the whole room got the state.
    TimePoint lastStateSent_;
    RatingSubscriber rating_;
    MoveLogSubscriber* moveLog_ = nullptr;
    SoundSubscriber* sound_ = nullptr;

    std::string whiteUser_;
    std::string blackUser_;
    std::int64_t whiteUserId_ = 0;
    std::int64_t blackUserId_ = 0;
    int whiteRating_ = 0;
    int blackRating_ = 0;
    bool whiteConnected_ = false;
    bool blackConnected_ = false;
    std::optional<TimePoint> whiteDeadline_;
    std::optional<TimePoint> blackDeadline_;
    int lastAnnouncedSeconds_ = -1;
    // Read-only watchers — never used by soft-disconnect / rebind / resign.
    std::vector<std::int64_t> spectators_;
    // PLAY seats require BIND_ROOM; private rooms do not (until Step 3).
    bool sessionTicketsRequired_ = false;

public:
    MatchRoom(int matchId, UserService& users, MoveLogSubscriber* moveLog,
              SoundSubscriber* sound, Logger* logger = nullptr);
    ~MatchRoom();

    MatchRoom(const MatchRoom&) = delete;
    MatchRoom& operator=(const MatchRoom&) = delete;

    int matchId() const;
    GameSession& session();
    const GameSession& session() const;
    // Advances the game to `now`; the result holds the events of that time.
    SessionResult advanceTo(TimePoint now);
    bool stateResyncDue(TimePoint now) const;
    void markStateSent(TimePoint now);
    void setSessionTicketsRequired(bool required);
    bool sessionTicketsRequired() const;

    void seatPlayers(const std::string& whiteUser, std::int64_t whiteUserId,
                     int whiteRating, const std::string& blackUser,
                     std::int64_t blackUserId, int blackRating);
    bool hasWhite() const;
    bool hasBlack() const;
    bool isWhiteConnected() const;
    bool isBlackConnected() const;
    const std::string& whiteUser() const;
    const std::string& blackUser() const;
    std::int64_t whiteUserId() const;
    std::int64_t blackUserId() const;
    // 'W' / 'B' if userId holds that seat; nullopt otherwise.
    std::optional<char> colorForUserId(std::int64_t userId) const;
    int whiteRating() const;
    int blackRating() const;

    void addSpectator(std::int64_t userId);
    bool removeSpectator(std::int64_t userId);
    void clearSpectators();
    const std::vector<std::int64_t>& spectators() const;

    bool hasSeatAwaitingReconnect() const;
    MarkDisconnectResult markDisconnected(std::int64_t userId, TimePoint now);
    SeatRebindInfo tryRebindSeat(std::int64_t userId, TimePoint now);

    // Remaining connected seat during a single soft-disconnect; '?' / 0 if none.
    char remainingConnectedColor() const;
    std::int64_t remainingConnectedUserId() const;
    bool hasRemainingConnected() const;

    // Floored whole seconds left on the active reconnect deadline; nullopt if none.
    std::optional<int> flooredSecondsRemaining(TimePoint now) const;
    bool reconnectDeadlineExpired(TimePoint now) const;
    bool takeCountdownAnnouncement(TimePoint now, int& outSeconds);
    void clearDisconnectDeadlines();
};

#endif
