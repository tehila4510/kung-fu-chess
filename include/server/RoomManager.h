#ifndef ROOM_MANAGER_H
#define ROOM_MANAGER_H

#include "auth/UserService.h"
#include "bus/MoveLogSubscriber.h"
#include "bus/SoundSubscriber.h"
#include "server/ConnectionRegistry.h"
#include "server/MatchRoom.h"
#include "server/OutboundMessage.h"
#include "server/redis/IGameAllocator.h"
#include "server/redis/IRoutingStore.h"
#include "server/redis/SessionTicketService.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <ostream>
#include <string>
#include <unordered_map>
#include <vector>

class Logger;
struct GameEvent;

struct RoomCommandResult {
    std::vector<OutboundMessage> messages;
    std::string errorReason;
};

// Per-room outbound batch (Auth publishes room:{id}:updates).
struct RoomMessageBatch {
    std::string roomId;
    std::vector<OutboundMessage> messages;
};

struct SoftDisconnectOutcome {
    enum class Kind { SoftMarked, DoubleDisconnect, NotFound, AlreadyOver };
    Kind kind = Kind::NotFound;
    std::vector<OutboundMessage> messages;
};

struct RebindOutcome {
    bool ok = false;
    int matchId = -1;
    char color = '?';
    bool roomBound = false;
    std::string boundRoomId;
    std::vector<OutboundMessage> messages;
};

struct SeatPlayerInfo {
    std::int64_t userId = 0;
    std::string username;
    int rating = 0;
};

struct WaitingRoom {
    std::string code;
    std::int64_t whiteUserId = 0;
    std::string whiteUsername;
    int whiteRating = 0;
};

// Test-only peer: force  without a full king-capture sequence.
struct RoomManagerTestPeer;

// Owns live MatchRooms + waiting rooms + shared move/sound subscribers.
// Never sends on the wire.
class RoomManager {
    friend struct RoomManagerTestPeer;

    using TimePoint = MatchRoom::TimePoint;

public:
    using UserReleasedFn = std::function<void(std::int64_t userId)>;

private:
    ConnectionRegistry& registry_;
    UserService& users_;
    SessionTicketService& tickets_;
    IRoutingStore& routing_;
    IGameAllocator& allocator_;
    Logger* logger_ = nullptr;
    MoveLogSubscriber moveLog_;
    SoundSubscriber sound_;
    std::map<int, std::unique_ptr<MatchRoom>> rooms_;
    int nextMatchId_ = 1;
    std::unordered_map<std::string, WaitingRoom> waitingByCode_;
    std::unordered_map<std::string, int> liveCodeToMatchId_;
    std::unordered_map<int, std::string> matchIdToCode_;
    UserReleasedFn onUserReleased_;

    void logInfo(const std::string& component, const std::string& message) const;

    OutboundMessage toUser(ConnectionHdl hdl, std::string payload) const;
    OutboundMessage toUserId(std::int64_t userId, std::string payload) const;
    void clearSeatUser(std::int64_t userId);
    ClientConn* clientForUserId(std::int64_t userId);
    const ClientConn* clientForUserId(std::int64_t userId) const;

    void appendBroadcast(const MatchRoom& room, const std::string& payload,
                         std::vector<OutboundMessage>& out) const;
    void clearConnectedSeats(MatchRoom& room);
    void detachSpectators(MatchRoom& room, std::vector<OutboundMessage>* out);
    void releaseLiveCode(int matchId);
    void eraseRoom(int matchId, std::vector<OutboundMessage>* out);
    void finishEndedMatch(MatchRoom& room, int matchId,
                          std::vector<OutboundMessage>* out);
    std::string rejectIfNotAuthenticatedForRoom(const ClientConn* client) const;
    void syncConnectedSeatRatings(const MatchRoom& room, int whiteRating,
                                  int blackRating);
    std::string serializeMatchState(const MatchRoom& room,
                                    const std::vector<GameEvent>& events,
                                    const std::string& status,
                                    const std::string& reason);

public:
    RoomManager(ConnectionRegistry& registry, UserService& users,
                SessionTicketService& tickets, IRoutingStore& routing,
                IGameAllocator& allocator, std::ostream& moveLogOut,
                std::string soundsDir, std::ostream& soundOut,
                Logger* logger = nullptr);

    // issueTickets: PLAY path issues HMAC tickets and leaves seats unbound until
    // BIND_ROOM. Private rooms use false (auto-bind, no ticket fields).
    // updateLocalRegistry: monolith true; Auth false (Edge applies seating).
    std::vector<OutboundMessage> createMatchForUsers(const SeatPlayerInfo& white,
                                                     const SeatPlayerInfo& black,
                                                     bool issueTickets,
                                                     bool updateLocalRegistry);
    std::vector<OutboundMessage> createMatch(ConnectionHdl white,
                                             ConnectionHdl black,
                                             bool issueTickets = false);
    RoomCommandResult createWaitingRoom(ConnectionHdl hdl,
                                        const std::string& optionalCode);
    RoomCommandResult createWaitingRoomForUser(const SeatPlayerInfo& host,
                                               const std::string& optionalCode,
                                               bool updateLocalRegistry);
    RoomCommandResult joinWaitingRoom(ConnectionHdl hdl, const std::string& code);
    RoomCommandResult joinWaitingRoomForUser(const SeatPlayerInfo& joiner,
                                             const std::string& code,
                                             bool updateLocalRegistry);
    RoomCommandResult cancelWaitingRoom(ConnectionHdl hdl);
    RoomCommandResult cancelWaitingRoomForUser(std::int64_t userId,
                                               bool updateLocalRegistry);
    bool isWaitingCreator(ConnectionHdl hdl) const;
    void removeSpectator(int matchId, ConnectionHdl hdl);
    // Viewer LEAVE_ROOM: remove from spectator list, return Authenticated + room_left.
    RoomCommandResult leaveSpectator(ConnectionHdl hdl);
    // Auth path: no local registry. "not_seated" when the user watches nothing.
    RoomCommandResult leaveSpectatorByUserId(std::int64_t userId);
    // Seated LEAVE_ROOM: immediate forfeit (not soft-disconnect); reuses endGame + finishEndedMatch.
    RoomCommandResult resignSeat(ConnectionHdl hdl);
    RoomCommandResult resignSeatByUserId(std::int64_t userId);

    std::vector<OutboundMessage> tearDownMatch(int matchId,
                                               ConnectionHdl exceptHdl);
    SoftDisconnectOutcome markSeatDisconnected(int matchId, ConnectionHdl hdl,
                                               TimePoint now);
    SoftDisconnectOutcome markSeatDisconnectedByUserId(int matchId,
                                                       std::int64_t userId,
                                                       TimePoint now);
    RebindOutcome tryRebind(const std::string& username, ConnectionHdl hdl,
                            int rating, std::int64_t userId);
    // Auth path: MatchRoom rebind + messages; no local registry seating.
    RebindOutcome tryRebindByUserId(const std::string& username, int rating,
                                    std::int64_t userId);
    // The room is advanced to `now` before the command is applied.
    RoomCommandResult handleSeatedCommand(
        ConnectionHdl hdl, const std::string& line,
        TimePoint now = std::chrono::steady_clock::now());
    // Auth / Pub/Sub path: seat identity is userId (no ConnectionHdl).
    RoomCommandResult handleSeatedCommandByUserId(
        const std::string& roomId, std::int64_t userId, const std::string& line,
        TimePoint now = std::chrono::steady_clock::now());
    // Advances every room to `now` and returns the messages to send.
    std::vector<OutboundMessage> tickAll(TimePoint now);
    std::vector<RoomMessageBatch> tickAllGrouped(TimePoint now);
    void clear();
    // Called when a finished or torn down match lets go of a player or viewer.
    // Needed where their connection is not in this server's registry.
    void setUserReleasedHandler(UserReleasedFn handler);
};

#endif
