#include "server/RoomManager.h"

#include "bus/GameEvent.h"
#include "protocol/StateSerializer.h"
#include "util/Logger.h"

#include <cctype>
#include <iostream>
#include <iterator>
#include <random>
#include <sstream>
#include <vector>

namespace {

std::string trimCopy(const std::string& input) {
    std::size_t begin = 0;
    while (begin < input.size() &&
           std::isspace(static_cast<unsigned char>(input[begin])) != 0) {
        ++begin;
    }
    std::size_t end = input.size();
    while (end > begin &&
           std::isspace(static_cast<unsigned char>(input[end - 1])) != 0) {
        --end;
    }
    return input.substr(begin, end - begin);
}

std::string normalizeRoomCode(const std::string& input) {
    std::string code = trimCopy(input);
    for (char& ch : code) {
        ch = static_cast<char>(
            std::toupper(static_cast<unsigned char>(ch)));
    }
    return code;
}

bool isValidRoomCode(const std::string& code) {
    if (code.size() < 3 || code.size() > 16) {
        return false;
    }
    for (const char ch : code) {
        const unsigned char uch = static_cast<unsigned char>(ch);
        if (std::isalnum(uch) == 0 && ch != '_') {
            return false;
        }
    }
    return true;
}

std::string generateRoomCodeCandidate() {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    static constexpr int kLen = 6;
    thread_local std::mt19937 rng{std::random_device{}()};
    std::uniform_int_distribution<int> dist(
        0, static_cast<int>(sizeof(kAlphabet) - 2));
    std::string code;
    code.reserve(kLen);
    for (int i = 0; i < kLen; ++i) {
        code.push_back(kAlphabet[dist(rng)]);
    }
    return code;
}

}  // namespace

RoomManager::RoomManager(ConnectionRegistry& registry, UserService& users,
                         SessionTicketService& tickets, IRoutingStore& routing,
                         IGameAllocator& allocator, std::ostream& moveLogOut,
                         std::string soundsDir, std::ostream& soundOut,
                         Logger* logger)
    : registry_(registry),
      users_(users),
      tickets_(tickets),
      routing_(routing),
      allocator_(allocator),
      logger_(logger),
      moveLog_(moveLogOut),
      sound_(std::move(soundsDir), soundOut) {}

void RoomManager::logInfo(const std::string& component,
                          const std::string& message) const {
    if (logger_ != nullptr) {
        logger_->log(LogLevel::Info, component, message);
    } else {
        std::cout << message << '\n';
    }
}

OutboundMessage RoomManager::toUser(ConnectionHdl hdl,
                                    std::string payload) const {
    const ClientConn* client = registry_.getClient(hdl);
    return OutboundMessage{client != nullptr ? client->userId : 0,
                           std::move(payload)};
}

OutboundMessage RoomManager::toUserId(std::int64_t userId,
                                      std::string payload) const {
    return OutboundMessage{userId, std::move(payload)};
}

void RoomManager::clearSeatUser(std::int64_t userId) {
    if (userId <= 0) {
        return;
    }
    const auto hdl = registry_.hdlForUserId(userId);
    if (hdl.has_value()) {
        registry_.clearSeat(*hdl);
    }
    if (onUserReleased_) {
        onUserReleased_(userId);
    }
}

void RoomManager::setUserReleasedHandler(UserReleasedFn handler) {
    onUserReleased_ = std::move(handler);
}

ClientConn* RoomManager::clientForUserId(std::int64_t userId) {
    if (userId <= 0) {
        return nullptr;
    }
    const auto hdl = registry_.hdlForUserId(userId);
    if (!hdl.has_value()) {
        return nullptr;
    }
    return registry_.getClient(*hdl);
}

const ClientConn* RoomManager::clientForUserId(std::int64_t userId) const {
    if (userId <= 0) {
        return nullptr;
    }
    const auto hdl = registry_.hdlForUserId(userId);
    if (!hdl.has_value()) {
        return nullptr;
    }
    return registry_.getClient(*hdl);
}

void RoomManager::appendBroadcast(const MatchRoom& room,
                                  const std::string& payload,
                                  std::vector<OutboundMessage>& out) const {
    if (room.isWhiteConnected() && room.whiteUserId() > 0) {
        out.push_back(toUserId(room.whiteUserId(), payload));
    }
    if (room.isBlackConnected() && room.blackUserId() > 0) {
        out.push_back(toUserId(room.blackUserId(), payload));
    }
    // Delivery skips users without a connection. On a split deployment the
    // connections are on the Edge, so this server cannot filter by them.
    for (const std::int64_t spectatorId : room.spectators()) {
        out.push_back(toUserId(spectatorId, payload));
    }
}

void RoomManager::clearConnectedSeats(MatchRoom& room) {
    if (room.isWhiteConnected()) {
        clearSeatUser(room.whiteUserId());
    }
    if (room.isBlackConnected()) {
        clearSeatUser(room.blackUserId());
    }
}

void RoomManager::detachSpectators(MatchRoom& room,
                                   std::vector<OutboundMessage>* out) {
    for (const std::int64_t spectatorId : room.spectators()) {
        if (out != nullptr) {
            out->push_back(
                toUserId(spectatorId, protocol::serializeErrorJson("match_gone")));
        }
        clearSeatUser(spectatorId);
    }
    room.clearSpectators();
}

void RoomManager::releaseLiveCode(int matchId) {
    auto codeIt = matchIdToCode_.find(matchId);
    if (codeIt == matchIdToCode_.end()) {
        return;
    }
    liveCodeToMatchId_.erase(codeIt->second);
    matchIdToCode_.erase(codeIt);
}

void RoomManager::eraseRoom(int matchId, std::vector<OutboundMessage>* out) {
    auto roomIt = rooms_.find(matchId);
    if (roomIt != rooms_.end()) {
        detachSpectators(*roomIt->second, out);
    }
    releaseLiveCode(matchId);
    try {
        routing_.clearRoomAuthoritative(std::to_string(matchId));
    } catch (const std::exception& ex) {
        logInfo("Routing",
                std::string("clearRoomAuthoritative failed: ") + ex.what());
    }
    rooms_.erase(matchId);
}

void RoomManager::finishEndedMatch(MatchRoom& room, int matchId,
                                   std::vector<OutboundMessage>* out) {
    if (room.hasSeatAwaitingReconnect()) {
        room.clearDisconnectDeadlines();
    }
    clearConnectedSeats(room);
    eraseRoom(matchId, out);
}

std::string RoomManager::rejectIfNotAuthenticatedForRoom(
    const ClientConn* client) const {
    if (client == nullptr) {
        return "not_authenticated";
    }
    if (client->state == ClientState::Viewer) {
        return "viewer_cannot_play";
    }
    if (client->state == ClientState::Queued) {
        return "already_searching";
    }
    if (client->state == ClientState::WaitingInRoom) {
        return "already_in_room";
    }
    if (client->state != ClientState::Authenticated) {
        return "not_authenticated";
    }
    return {};
}

void RoomManager::syncConnectedSeatRatings(const MatchRoom& room, int whiteRating,
                                           int blackRating) {
    if (room.isWhiteConnected()) {
        ClientConn* white = clientForUserId(room.whiteUserId());
        if (white != nullptr) {
            white->rating = whiteRating;
        }
    }
    if (room.isBlackConnected()) {
        ClientConn* black = clientForUserId(room.blackUserId());
        if (black != nullptr) {
            black->rating = blackRating;
        }
    }
}

std::string RoomManager::serializeMatchState(
    const MatchRoom& room, const std::vector<GameEvent>& events,
    const std::string& status, const std::string& reason) {
    int whiteRating = -1;
    int blackRating = -1;
    if (room.session().engine().isGameOver() && !room.whiteUser().empty() &&
        !room.blackUser().empty()) {
        whiteRating = users_.getRating(room.whiteUser());
        blackRating = users_.getRating(room.blackUser());
        syncConnectedSeatRatings(room, whiteRating, blackRating);
    }
    return protocol::serializeGameStateJson(room.session().engine(), events,
                                            status, reason, whiteRating,
                                            blackRating);
}

std::vector<OutboundMessage> RoomManager::createMatchForUsers(
    const SeatPlayerInfo& white, const SeatPlayerInfo& black, bool issueTickets,
    bool updateLocalRegistry) {
    std::vector<OutboundMessage> out;
    if (white.userId <= 0 || black.userId <= 0 || white.username.empty() ||
        black.username.empty()) {
        return out;
    }

    const int matchId = nextMatchId_++;
    const std::string roomId = std::to_string(matchId);

    if (issueTickets) {
        const auto authContainer = allocator_.allocate();
        if (!authContainer.has_value()) {
            logInfo("Routing", "allocate failed: no registered containers");
            return out;
        }
        try {
            routing_.setRoomAuthoritative(roomId, *authContainer);
        } catch (const std::exception& ex) {
            logInfo("Routing",
                    std::string("setRoomAuthoritative failed: ") + ex.what());
            return out;
        }
    }

    auto room =
        std::make_unique<MatchRoom>(matchId, users_, &moveLog_, &sound_, logger_);
    room->seatPlayers(white.username, white.userId, white.rating, black.username,
                      black.userId, black.rating);
    room->setSessionTicketsRequired(issueTickets);

    std::string ticketW;
    std::string ticketB;
    if (updateLocalRegistry) {
        const auto whiteHdl = registry_.hdlForUserId(white.userId);
        const auto blackHdl = registry_.hdlForUserId(black.userId);
        if (!whiteHdl || !blackHdl) {
            return {};
        }
        registry_.setSeated(*whiteHdl, matchId, 'W');
        registry_.setSeated(*blackHdl, matchId, 'B');
        if (issueTickets) {
            registry_.clearRoomBound(*whiteHdl);
            registry_.clearRoomBound(*blackHdl);
        } else {
            registry_.setRoomBound(*whiteHdl, roomId);
            registry_.setRoomBound(*blackHdl, roomId);
        }
    }
    if (issueTickets) {
        ticketW = tickets_.issue(white.userId, roomId);
        ticketB = tickets_.issue(black.userId, roomId);
    }

    const auto events = room->session().drainEvents();
    const std::string welcomeW = protocol::serializeWelcomeJson(
        'W', white.username, white.rating, black.username, black.rating, roomId,
        white.userId, ticketW);
    const std::string welcomeB = protocol::serializeWelcomeJson(
        'B', white.username, white.rating, black.username, black.rating, roomId,
        black.userId, ticketB);
    const std::string stateW = protocol::serializeGameStateJson(
        room->session().engine(), events, "ok", "welcome");
    const std::string stateB = protocol::serializeGameStateJson(
        room->session().engine(), events, "ok", "welcome");
    out.push_back(toUserId(white.userId, welcomeW));
    out.push_back(toUserId(white.userId, stateW));
    out.push_back(toUserId(black.userId, welcomeB));
    out.push_back(toUserId(black.userId, stateB));

    {
        std::ostringstream oss;
        oss << "Match " << matchId << ": " << white.username << " (W) vs "
            << black.username << " (B)";
        logInfo("Match", oss.str());
    }

    rooms_[matchId] = std::move(room);
    return out;
}

std::vector<OutboundMessage> RoomManager::createMatch(ConnectionHdl white,
                                                      ConnectionHdl black,
                                                      bool issueTickets) {
    ClientConn* whiteClient = registry_.getClient(white);
    ClientConn* blackClient = registry_.getClient(black);
    if (whiteClient == nullptr || blackClient == nullptr) {
        return {};
    }
    SeatPlayerInfo w{whiteClient->userId, whiteClient->username,
                     whiteClient->rating};
    SeatPlayerInfo b{blackClient->userId, blackClient->username,
                     blackClient->rating};
    return createMatchForUsers(w, b, issueTickets, true);
}

RoomCommandResult RoomManager::createWaitingRoomForUser(
    const SeatPlayerInfo& host, const std::string& optionalCode,
    bool updateLocalRegistry) {
    RoomCommandResult result;
    if (host.userId <= 0 || host.username.empty()) {
        result.errorReason = "not_authenticated";
        return result;
    }

    std::string code = normalizeRoomCode(optionalCode);
    if (code.empty()) {
        bool generated = false;
        for (int attempt = 0; attempt < 16; ++attempt) {
            const std::string candidate = generateRoomCodeCandidate();
            if (waitingByCode_.count(candidate) == 0 &&
                liveCodeToMatchId_.count(candidate) == 0) {
                code = candidate;
                generated = true;
                break;
            }
        }
        if (!generated) {
            result.errorReason = "room_code_generate_failed";
            return result;
        }
    } else {
        if (!isValidRoomCode(code)) {
            result.errorReason = "invalid_room_code";
            return result;
        }
        if (waitingByCode_.count(code) != 0 ||
            liveCodeToMatchId_.count(code) != 0) {
            result.errorReason = "room_code_taken";
            return result;
        }
    }

    WaitingRoom waiting;
    waiting.code = code;
    waiting.whiteUserId = host.userId;
    waiting.whiteUsername = host.username;
    waiting.whiteRating = host.rating;
    waitingByCode_[code] = waiting;

    if (updateLocalRegistry) {
        const auto hdl = registry_.hdlForUserId(host.userId);
        if (!hdl) {
            waitingByCode_.erase(code);
            result.errorReason = "not_authenticated";
            return result;
        }
        registry_.setWaitingInRoom(*hdl, code);
    }

    result.messages.push_back(
        toUserId(host.userId, protocol::serializeRoomWaitingJson(code)));
    {
        std::ostringstream oss;
        oss << "Room " << code << " waiting (host " << host.username << ")";
        logInfo("Room", oss.str());
    }
    return result;
}

RoomCommandResult RoomManager::createWaitingRoom(
    ConnectionHdl hdl, const std::string& optionalCode) {
    RoomCommandResult result;
    const ClientConn* client = registry_.getClient(hdl);
    result.errorReason = rejectIfNotAuthenticatedForRoom(client);
    if (!result.errorReason.empty()) {
        return result;
    }
    SeatPlayerInfo host{client->userId, client->username, client->rating};
    return createWaitingRoomForUser(host, optionalCode, true);
}

RoomCommandResult RoomManager::joinWaitingRoomForUser(
    const SeatPlayerInfo& joiner, const std::string& code,
    bool updateLocalRegistry) {
    RoomCommandResult result;
    if (joiner.userId <= 0 || joiner.username.empty()) {
        result.errorReason = "not_authenticated";
        return result;
    }

    const std::string normalized = normalizeRoomCode(code);
    if (!isValidRoomCode(normalized)) {
        result.errorReason = "invalid_room_code";
        return result;
    }

    auto waitingIt = waitingByCode_.find(normalized);
    if (waitingIt == waitingByCode_.end()) {
        auto liveIt = liveCodeToMatchId_.find(normalized);
        if (liveIt == liveCodeToMatchId_.end()) {
            result.errorReason = "room_not_found";
            return result;
        }

        auto roomIt = rooms_.find(liveIt->second);
        if (roomIt == rooms_.end()) {
            result.errorReason = "match_gone";
            return result;
        }

        MatchRoom& room = *roomIt->second;
        if (updateLocalRegistry) {
            const auto hdl = registry_.hdlForUserId(joiner.userId);
            if (!hdl) {
                result.errorReason = "not_authenticated";
                return result;
            }
            registry_.setViewer(*hdl, joiner.username, joiner.rating,
                                room.matchId());
        }
        room.addSpectator(joiner.userId);

        result.messages.push_back(toUserId(
            joiner.userId,
            protocol::serializeWelcomeJson('?', room.whiteUser(),
                                           room.whiteRating(), room.blackUser(),
                                           room.blackRating())));
        result.messages.push_back(toUserId(
            joiner.userId,
            protocol::serializeGameStateJson(room.session().engine(), {}, "ok",
                                             "spectate")));
        {
            std::ostringstream oss;
            oss << "Viewer " << joiner.username << " joined match "
                << room.matchId() << " via room " << normalized;
            logInfo("Spectator", oss.str());
        }
        return result;
    }

    const WaitingRoom waiting = waitingIt->second;
    waitingByCode_.erase(waitingIt);

    SeatPlayerInfo host{waiting.whiteUserId, waiting.whiteUsername,
                        waiting.whiteRating};
    const int assignedMatchId = nextMatchId_;
    result.messages =
        createMatchForUsers(host, joiner, false, updateLocalRegistry);
    if (result.messages.empty()) {
        waitingByCode_[normalized] = waiting;
        if (updateLocalRegistry) {
            const auto hostHdl = registry_.hdlForUserId(waiting.whiteUserId);
            if (hostHdl) {
                registry_.setWaitingInRoom(*hostHdl, normalized);
            }
        }
        result.errorReason = "not_authenticated";
        return result;
    }

    liveCodeToMatchId_[normalized] = assignedMatchId;
    matchIdToCode_[assignedMatchId] = normalized;
    {
        std::ostringstream oss;
        oss << "Room " << normalized << " started as match " << assignedMatchId;
        logInfo("Room", oss.str());
    }
    return result;
}

RoomCommandResult RoomManager::joinWaitingRoom(ConnectionHdl hdl,
                                               const std::string& code) {
    RoomCommandResult result;
    const ClientConn* client = registry_.getClient(hdl);
    result.errorReason = rejectIfNotAuthenticatedForRoom(client);
    if (!result.errorReason.empty()) {
        return result;
    }
    SeatPlayerInfo joiner{client->userId, client->username, client->rating};
    return joinWaitingRoomForUser(joiner, code, true);
}

RoomCommandResult RoomManager::cancelWaitingRoomForUser(
    std::int64_t userId, bool updateLocalRegistry) {
    RoomCommandResult result;
    if (userId <= 0) {
        result.errorReason = "not_seated";
        return result;
    }

    auto waitingIt = waitingByCode_.end();
    for (auto it = waitingByCode_.begin(); it != waitingByCode_.end(); ++it) {
        if (it->second.whiteUserId == userId) {
            waitingIt = it;
            break;
        }
    }
    if (waitingIt == waitingByCode_.end()) {
        if (updateLocalRegistry) {
            const auto hdl = registry_.hdlForUserId(userId);
            if (hdl) {
                registry_.setAuthenticatedFromWaiting(*hdl);
            }
        }
        result.errorReason = "not_seated";
        return result;
    }

    const std::string erasedCode = waitingIt->first;
    waitingByCode_.erase(waitingIt);
    if (updateLocalRegistry) {
        const auto hdl = registry_.hdlForUserId(userId);
        if (hdl) {
            registry_.setAuthenticatedFromWaiting(*hdl);
        }
    }
    result.messages.push_back(
        toUserId(userId, protocol::serializeRoomLeftJson()));
    logInfo("Room", "Room " + erasedCode + " cancelled by host");
    return result;
}

RoomCommandResult RoomManager::cancelWaitingRoom(ConnectionHdl hdl) {
    RoomCommandResult result;
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr || client->state != ClientState::WaitingInRoom) {
        result.errorReason = "not_seated";
        return result;
    }
    return cancelWaitingRoomForUser(client->userId, true);
}

bool RoomManager::isWaitingCreator(ConnectionHdl hdl) const {
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr || client->state != ClientState::WaitingInRoom ||
        client->userId <= 0) {
        return false;
    }
    for (const auto& entry : waitingByCode_) {
        if (entry.second.whiteUserId == client->userId) {
            return true;
        }
    }
    return false;
}

void RoomManager::removeSpectator(int matchId, ConnectionHdl hdl) {
    auto roomIt = rooms_.find(matchId);
    if (roomIt == rooms_.end()) {
        return;
    }
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr) {
        return;
    }
    roomIt->second->removeSpectator(client->userId);
}

RoomCommandResult RoomManager::leaveSpectator(ConnectionHdl hdl) {
    RoomCommandResult result;
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr || client->state != ClientState::Viewer ||
        client->matchId < 0) {
        result.errorReason = "not_seated";
        return result;
    }

    const int matchId = client->matchId;
    const std::int64_t userId = client->userId;
    auto roomIt = rooms_.find(matchId);
    if (roomIt == rooms_.end()) {
        registry_.clearSeat(hdl);
        result.errorReason = "match_gone";
        return result;
    }

    roomIt->second->removeSpectator(userId);
    registry_.clearSeat(hdl);
    result.messages.push_back(toUserId(userId, protocol::serializeRoomLeftJson()));
    logInfo("Spectator", "Viewer left match " + std::to_string(matchId));
    return result;
}

RoomCommandResult RoomManager::leaveSpectatorByUserId(std::int64_t userId) {
    RoomCommandResult result;
    for (auto& entry : rooms_) {
        if (!entry.second->removeSpectator(userId)) {
            continue;
        }
        result.messages.push_back(
            toUserId(userId, protocol::serializeRoomLeftJson()));
        logInfo("Spectator", "Viewer left match " + std::to_string(entry.first));
        return result;
    }
    result.errorReason = "not_seated";
    return result;
}

RoomCommandResult RoomManager::resignSeat(ConnectionHdl hdl) {
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr || client->state != ClientState::Seated ||
        client->matchId < 0) {
        RoomCommandResult result;
        result.errorReason = "not_seated";
        return result;
    }
    return resignSeatByUserId(client->userId);
}

RoomCommandResult RoomManager::resignSeatByUserId(std::int64_t userId) {
    RoomCommandResult result;
    if (userId <= 0) {
        result.errorReason = "not_seated";
        return result;
    }

    int matchId = -1;
    char resignColor = '?';
    for (auto& entry : rooms_) {
        const auto color = entry.second->colorForUserId(userId);
        if (color.has_value()) {
            matchId = entry.first;
            resignColor = *color;
            break;
        }
    }
    if (matchId < 0 || (resignColor != 'W' && resignColor != 'B')) {
        result.errorReason = "not_seated";
        return result;
    }

    auto roomIt = rooms_.find(matchId);
    if (roomIt == rooms_.end()) {
        result.errorReason = "match_gone";
        return result;
    }

    MatchRoom& room = *roomIt->second;
    if (room.session().engine().isGameOver()) {
        result.errorReason = "match_gone";
        return result;
    }

    const char winner = (resignColor == 'W') ? 'B' : 'W';
    if (room.hasSeatAwaitingReconnect()) {
        room.clearDisconnectDeadlines();
    }

    room.session().endGame(winner, "player_resigned");
    const auto events = room.session().drainEvents();
    const std::string stateYou =
        serializeMatchState(room, events, "ok", "you_resigned");
    const std::string stateOpponent =
        serializeMatchState(room, events, "ok", "opponent_resigned");
    const std::string stateSpectator =
        serializeMatchState(room, events, "ok", "player_resigned");

    result.messages.push_back(toUserId(userId, stateYou));

    const bool resignerIsWhite = resignColor == 'W';
    if (resignerIsWhite) {
        if (room.isBlackConnected()) {
            result.messages.push_back(
                toUserId(room.blackUserId(), stateOpponent));
        }
    } else if (room.isWhiteConnected()) {
        result.messages.push_back(
            toUserId(room.whiteUserId(), stateOpponent));
    }

    for (const std::int64_t spectatorId : room.spectators()) {
        result.messages.push_back(toUserId(spectatorId, stateSpectator));
    }

    finishEndedMatch(room, matchId, &result.messages);
    {
        std::ostringstream oss;
        oss << "Match " << matchId << ": player resigned (" << resignColor
            << "), winner " << winner;
        logInfo("Match", oss.str());
    }
    return result;
}

std::vector<OutboundMessage> RoomManager::tearDownMatch(
    int matchId, ConnectionHdl exceptHdl) {
    std::vector<OutboundMessage> out;
    auto roomIt = rooms_.find(matchId);
    if (roomIt == rooms_.end()) {
        return out;
    }
    MatchRoom& room = *roomIt->second;

    const ClientConn* exceptClient = registry_.getClient(exceptHdl);
    const std::int64_t exceptUserId =
        exceptClient != nullptr ? exceptClient->userId : 0;

    auto resetOpponent = [this, exceptUserId, &out](bool connected,
                                                    std::int64_t otherUserId) {
        if (!connected || otherUserId <= 0 || otherUserId == exceptUserId) {
            return;
        }
        if (clientForUserId(otherUserId) == nullptr) {
            return;
        }
        out.push_back(toUserId(
            otherUserId, protocol::serializeErrorJson("opponent_disconnected")));
        clearSeatUser(otherUserId);
    };

    resetOpponent(room.isWhiteConnected(), room.whiteUserId());
    resetOpponent(room.isBlackConnected(), room.blackUserId());
    eraseRoom(matchId, &out);
    return out;
}

SoftDisconnectOutcome RoomManager::markSeatDisconnected(int matchId,
                                                        ConnectionHdl hdl,
                                                        TimePoint now) {
    const ClientConn* client = registry_.getClient(hdl);
    const std::int64_t userId = client != nullptr ? client->userId : 0;
    return markSeatDisconnectedByUserId(matchId, userId, now);
}

SoftDisconnectOutcome RoomManager::markSeatDisconnectedByUserId(
    int matchId, std::int64_t userId, TimePoint now) {
    SoftDisconnectOutcome outcome;
    auto roomIt = rooms_.find(matchId);
    if (roomIt == rooms_.end()) {
        return outcome;
    }
    MatchRoom& room = *roomIt->second;

    if (room.session().engine().isGameOver()) {
        outcome.kind = SoftDisconnectOutcome::Kind::AlreadyOver;
        clearConnectedSeats(room);
        eraseRoom(matchId, &outcome.messages);
        return outcome;
    }

    const MarkDisconnectResult marked = room.markDisconnected(userId, now);
    if (marked == MarkDisconnectResult::NotASeat) {
        return outcome;
    }
    if (marked == MarkDisconnectResult::DoubleDisconnect) {
        outcome.kind = SoftDisconnectOutcome::Kind::DoubleDisconnect;
        eraseRoom(matchId, &outcome.messages);
        return outcome;
    }

    outcome.kind = SoftDisconnectOutcome::Kind::SoftMarked;
    int seconds = 0;
    if (room.takeCountdownAnnouncement(now, seconds) &&
        room.hasRemainingConnected()) {
        outcome.messages.push_back(toUserId(
            room.remainingConnectedUserId(),
            protocol::serializeOpponentDisconnectedJson(seconds)));
    }
    return outcome;
}

RebindOutcome RoomManager::tryRebindByUserId(const std::string& username,
                                             int rating, std::int64_t userId) {
    RebindOutcome outcome;
    if (username.empty() || userId <= 0) {
        return outcome;
    }

    const TimePoint now = std::chrono::steady_clock::now();
    for (auto& entry : rooms_) {
        MatchRoom& room = *entry.second;
        if (!room.hasSeatAwaitingReconnect()) {
            continue;
        }
        const SeatRebindInfo seat = room.tryRebindSeat(userId, now);
        if (!seat.ok) {
            continue;
        }

        const std::string roomId = std::to_string(room.matchId());
        std::string ticket;
        if (room.sessionTicketsRequired()) {
            ticket = tickets_.issue(userId, roomId);
            outcome.roomBound = false;
            outcome.boundRoomId.clear();
        } else {
            outcome.roomBound = true;
            outcome.boundRoomId = roomId;
        }

        const auto events = room.session().drainEvents();
        outcome.ok = true;
        outcome.matchId = room.matchId();
        outcome.color = seat.color;
        outcome.messages.push_back(
            toUserId(userId, protocol::serializeAuthOkJson(username, rating,
                                                          "player")));
        outcome.messages.push_back(toUserId(
            userId, protocol::serializeWelcomeJson(
                        seat.color, room.whiteUser(), room.whiteRating(),
                        room.blackUser(), room.blackRating(), roomId, userId,
                        ticket)));
        outcome.messages.push_back(toUserId(
            userId, protocol::serializeGameStateJson(room.session().engine(),
                                                     events, "ok", "rebind")));
        if (seat.hasOpponent && seat.opponentUserId > 0) {
            outcome.messages.push_back(toUserId(
                seat.opponentUserId,
                protocol::serializeOpponentReconnectedJson()));
        }
        return outcome;
    }
    return outcome;
}

RebindOutcome RoomManager::tryRebind(const std::string& username,
                                     ConnectionHdl hdl, int rating,
                                     std::int64_t userId) {
    RebindOutcome outcome = tryRebindByUserId(username, rating, userId);
    if (!outcome.ok) {
        return outcome;
    }
    registry_.setAuthenticated(hdl, username, rating, userId);
    registry_.setSeated(hdl, outcome.matchId, outcome.color);
    if (outcome.roomBound) {
        registry_.setRoomBound(hdl, outcome.boundRoomId);
    } else {
        registry_.clearRoomBound(hdl);
    }
    return outcome;
}

RoomCommandResult RoomManager::handleSeatedCommand(ConnectionHdl hdl,
                                                   const std::string& line,
                                                   TimePoint now) {
    RoomCommandResult result;
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr || client->state != ClientState::Seated ||
        client->matchId < 0) {
        result.errorReason = "not_seated";
        return result;
    }
    if (!client->roomBound) {
        result.errorReason = "not_bound";
        return result;
    }

    return handleSeatedCommandByUserId(std::to_string(client->matchId),
                                       client->userId, line, now);
}

RoomCommandResult RoomManager::handleSeatedCommandByUserId(
    const std::string& roomId, std::int64_t userId, const std::string& line,
    TimePoint now) {
    RoomCommandResult result;
    if (userId <= 0 || roomId.empty()) {
        result.errorReason = "not_seated";
        return result;
    }

    int matchId = 0;
    try {
        matchId = std::stoi(roomId);
    } catch (...) {
        result.errorReason = "match_gone";
        return result;
    }
    if (matchId <= 0 || std::to_string(matchId) != roomId) {
        result.errorReason = "match_gone";
        return result;
    }

    auto roomIt = rooms_.find(matchId);
    if (roomIt == rooms_.end()) {
        result.errorReason = "match_gone";
        return result;
    }

    MatchRoom& room = *roomIt->second;
    const auto color = room.colorForUserId(userId);
    if (!color.has_value()) {
        result.errorReason = "not_seated";
        return result;
    }
    if (room.hasSeatAwaitingReconnect()) {
        result.errorReason = "awaiting_reconnect";
        return result;
    }

    // Judge the command against the board as it is now, not at the last tick.
    std::vector<GameEvent> events = room.advanceTo(now).events;
    const SessionResult sessionResult =
        room.session().handleCommand(*color, line);
    events.insert(events.end(), sessionResult.events.begin(),
                  sessionResult.events.end());
    const std::string status = sessionResult.accepted ? "ok" : "rejected";
    appendBroadcast(
        room,
        serializeMatchState(room, events, status, sessionResult.reason),
        result.messages);
    room.markStateSent(now);
    // Tear down after broadcast so ELO (from GameEnded) and final state go out first.
    if (room.session().engine().isGameOver() &&
        !room.hasSeatAwaitingReconnect()) {
        finishEndedMatch(room, matchId, &result.messages);
    }
    return result;
}

std::vector<OutboundMessage> RoomManager::tickAll(TimePoint now) {
    std::vector<OutboundMessage> out;
    for (RoomMessageBatch& batch : tickAllGrouped(now)) {
        out.insert(out.end(),
                   std::make_move_iterator(batch.messages.begin()),
                   std::make_move_iterator(batch.messages.end()));
    }
    return out;
}

std::vector<RoomMessageBatch> RoomManager::tickAllGrouped(TimePoint now) {
    std::vector<RoomMessageBatch> batches;
    std::vector<int> roomsToErase;

    for (auto& entry : rooms_) {
        MatchRoom& room = *entry.second;
        const int matchId = entry.first;
        RoomMessageBatch batch;
        batch.roomId = std::to_string(matchId);

        if (room.hasSeatAwaitingReconnect()) {
            if (room.reconnectDeadlineExpired(now)) {
                if (room.hasRemainingConnected()) {
                    const char winner = room.remainingConnectedColor();
                    room.session().endGame(winner, "disconnect_timeout");
                    const auto events = room.session().drainEvents();
                    appendBroadcast(
                        room,
                        serializeMatchState(room, events, "ok",
                                            "disconnect_timeout"),
                        batch.messages);
                    clearConnectedSeats(room);
                }
                roomsToErase.push_back(matchId);
                if (!batch.messages.empty()) {
                    batches.push_back(std::move(batch));
                }
                continue;
            }

            int seconds = 0;
            if (room.takeCountdownAnnouncement(now, seconds) &&
                room.hasRemainingConnected()) {
                batch.messages.push_back(toUserId(
                    room.remainingConnectedUserId(),
                    protocol::serializeOpponentDisconnectedJson(seconds)));
            }
        }

        GameSession& session = room.session();
        const bool wasOver = session.engine().isGameOver();
        const SessionResult sessionResult = room.advanceTo(now);
        const bool nowOver = session.engine().isGameOver();

        // Clients move pieces and count rests themselves, so only a change is
        // sent, plus a periodic copy.
        if (!sessionResult.events.empty() || sessionResult.arrived ||
            room.stateResyncDue(now)) {
            appendBroadcast(
                room,
                serializeMatchState(room, sessionResult.events, "ok", "tick"),
                batch.messages);
            room.markStateSent(now);
        }

        // Normal win (both seats connected) or game-over during soft-disconnect.
        // Defer erase until after the loop so we do not invalidate rooms_ iterators.
        if (nowOver && (!room.hasSeatAwaitingReconnect() || !wasOver)) {
            roomsToErase.push_back(matchId);
        }
        if (!batch.messages.empty()) {
            batches.push_back(std::move(batch));
        }
    }

    for (const int matchId : roomsToErase) {
        auto roomIt = rooms_.find(matchId);
        if (roomIt == rooms_.end()) {
            continue;
        }
        RoomMessageBatch batch;
        batch.roomId = std::to_string(matchId);
        finishEndedMatch(*roomIt->second, matchId, &batch.messages);
        if (!batch.messages.empty()) {
            batches.push_back(std::move(batch));
        }
    }
    return batches;
}

void RoomManager::clear() {
    for (auto& entry : rooms_) {
        detachSpectators(*entry.second, nullptr);
    }
    rooms_.clear();
    waitingByCode_.clear();
    liveCodeToMatchId_.clear();
    matchIdToCode_.clear();
}
