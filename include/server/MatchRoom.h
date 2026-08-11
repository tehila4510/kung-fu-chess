#ifndef MATCH_ROOM_H
#define MATCH_ROOM_H

#ifndef ASIO_STANDALONE
#define ASIO_STANDALONE
#endif
#ifndef _WEBSOCKETPP_CPP11_STL_
#define _WEBSOCKETPP_CPP11_STL_
#endif
#ifndef _WEBSOCKETPP_CPP11_THREAD_
#define _WEBSOCKETPP_CPP11_THREAD_
#endif

#include "auth/UserService.h"
#include "bus/MoveLogSubscriber.h"
#include "bus/RatingSubscriber.h"
#include "bus/SoundSubscriber.h"
#include "server/GameSession.h"

class Logger;

#include <websocketpp/common/connection_hdl.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

using ConnectionHdl = websocketpp::connection_hdl;

enum class MarkDisconnectResult {
    SoftMarked,
    DoubleDisconnect,
    NotASeat
};

struct SeatRebindInfo {
    bool ok = false;
    char color = '?';
    ConnectionHdl opponentHdl;
    bool hasOpponent = false;
};

// One live match: owns GameSession + per-match RatingSubscriber.
class MatchRoom {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    // Fallback when RECONNECT_TIMEOUT_MS unset.
    static constexpr int kDefaultReconnectTimeoutMs = 20000;

    static int reconnectTimeoutMs();

private:
    int matchId_ = 0;
    GameSession session_;
    RatingSubscriber rating_;
    MoveLogSubscriber* moveLog_ = nullptr;
    SoundSubscriber* sound_ = nullptr;

    ConnectionHdl white_;
    ConnectionHdl black_;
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
    std::vector<ConnectionHdl> spectators_;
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
    void setSessionTicketsRequired(bool required);
    bool sessionTicketsRequired() const;

    void seatPlayers(ConnectionHdl white, const std::string& whiteUser,
                     std::int64_t whiteUserId, int whiteRating,
                     ConnectionHdl black, const std::string& blackUser,
                     std::int64_t blackUserId, int blackRating);
    ConnectionHdl whiteHdl() const;
    ConnectionHdl blackHdl() const;
    bool hasWhite() const;
    bool hasBlack() const;
    bool isWhiteConnected() const;
    bool isBlackConnected() const;
    const std::string& whiteUser() const;
    const std::string& blackUser() const;
    std::int64_t whiteUserId() const;
    std::int64_t blackUserId() const;
    int whiteRating() const;
    int blackRating() const;

    void addSpectator(ConnectionHdl hdl);
    bool removeSpectator(ConnectionHdl hdl);
    void clearSpectators();
    const std::vector<ConnectionHdl>& spectators() const;

    bool hasSeatAwaitingReconnect() const;
    MarkDisconnectResult markDisconnected(ConnectionHdl hdl, TimePoint now);
    SeatRebindInfo tryRebindSeat(std::int64_t userId, ConnectionHdl newHdl,
                                 TimePoint now);

    // Remaining connected seat during a single soft-disconnect; '?' / empty if none.
    char remainingConnectedColor() const;
    ConnectionHdl remainingConnectedHdl() const;
    bool hasRemainingConnected() const;

    // Floored whole seconds left on the active reconnect deadline; nullopt if none.
    std::optional<int> flooredSecondsRemaining(TimePoint now) const;
    bool reconnectDeadlineExpired(TimePoint now) const;
    bool takeCountdownAnnouncement(TimePoint now, int& outSeconds);
    void clearDisconnectDeadlines();
};

#endif
