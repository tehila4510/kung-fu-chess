#include "server/RoomManager.h"

#include "protocol/StateSerializer.h"

#include <iostream>
#include <vector>

namespace {

bool sameConnection(ConnectionHdl a, ConnectionHdl b) {
    return !a.owner_before(b) && !b.owner_before(a);
}

}  // namespace

RoomManager::RoomManager(ConnectionRegistry& registry, UserService& users,
                         std::ostream& moveLogOut, std::string soundsDir,
                         std::ostream& soundOut)
    : registry_(registry),
      users_(users),
      moveLog_(moveLogOut),
      sound_(std::move(soundsDir), soundOut) {}

void RoomManager::appendBroadcast(const MatchRoom& room,
                                  const std::string& payload,
                                  std::vector<OutboundMessage>& out) const {
    if (room.isWhiteConnected()) {
        out.push_back(OutboundMessage{room.whiteHdl(), payload});
    }
    if (room.isBlackConnected()) {
        out.push_back(OutboundMessage{room.blackHdl(), payload});
    }
    // TODO: full viewer support (Rooms feature)
}

void RoomManager::clearConnectedSeats(MatchRoom& room) {
    if (room.isWhiteConnected()) {
        registry_.clearSeat(room.whiteHdl());
    }
    if (room.isBlackConnected()) {
        registry_.clearSeat(room.blackHdl());
    }
}

std::vector<OutboundMessage> RoomManager::createMatch(ConnectionHdl white,
                                                      ConnectionHdl black) {
    std::vector<OutboundMessage> out;
    ClientConn* whiteClient = registry_.getClient(white);
    ClientConn* blackClient = registry_.getClient(black);
    if (whiteClient == nullptr || blackClient == nullptr) {
        return out;
    }

    const int matchId = nextMatchId_++;
    auto room = std::make_unique<MatchRoom>(matchId, users_, &moveLog_, &sound_);
    room->seatPlayers(white, whiteClient->username, black, blackClient->username);

    registry_.setSeated(white, matchId, 'W');
    registry_.setSeated(black, matchId, 'B');

    const auto events = room->session().drainEvents();
    const std::string welcomeW = protocol::serializeWelcomeJson('W');
    const std::string welcomeB = protocol::serializeWelcomeJson('B');
    const std::string stateW = protocol::serializeGameStateJson(
        room->session().engine(), events, "ok", "welcome");
    const std::string stateB = protocol::serializeGameStateJson(
        room->session().engine(), events, "ok", "welcome");
    out.push_back(OutboundMessage{white, welcomeW});
    out.push_back(OutboundMessage{white, stateW});
    out.push_back(OutboundMessage{black, welcomeB});
    out.push_back(OutboundMessage{black, stateB});

    std::cout << "Match " << matchId << ": " << whiteClient->username
              << " (W) vs " << blackClient->username << " (B)\n";

    rooms_[matchId] = std::move(room);
    return out;
}

std::vector<OutboundMessage> RoomManager::tearDownMatch(
    int matchId, ConnectionHdl exceptHdl) {
    std::vector<OutboundMessage> out;
    auto roomIt = rooms_.find(matchId);
    if (roomIt == rooms_.end()) {
        return out;
    }
    MatchRoom& room = *roomIt->second;

    auto resetOpponent = [this, &exceptHdl, &out](bool connected, ConnectionHdl other) {
        if (!connected) {
            return;
        }
        if (sameConnection(other, exceptHdl)) {
            return;
        }
        if (registry_.getClient(other) == nullptr) {
            return;
        }
        out.push_back(OutboundMessage{
            other, protocol::serializeErrorJson("opponent_disconnected")});
        registry_.clearSeat(other);
    };

    resetOpponent(room.isWhiteConnected(), room.whiteHdl());
    resetOpponent(room.isBlackConnected(), room.blackHdl());
    rooms_.erase(roomIt);
    return out;
}

SoftDisconnectOutcome RoomManager::markSeatDisconnected(int matchId,
                                                        ConnectionHdl hdl,
                                                        TimePoint now) {
    SoftDisconnectOutcome outcome;
    auto roomIt = rooms_.find(matchId);
    if (roomIt == rooms_.end()) {
        return outcome;
    }
    MatchRoom& room = *roomIt->second;

    if (room.session().engine().isGameOver()) {
        outcome.kind = SoftDisconnectOutcome::Kind::AlreadyOver;
        clearConnectedSeats(room);
        rooms_.erase(roomIt);
        return outcome;
    }

    const MarkDisconnectResult marked = room.markDisconnected(hdl, now);
    if (marked == MarkDisconnectResult::NotASeat) {
        return outcome;
    }
    if (marked == MarkDisconnectResult::DoubleDisconnect) {
        outcome.kind = SoftDisconnectOutcome::Kind::DoubleDisconnect;
        rooms_.erase(roomIt);
        return outcome;
    }

    outcome.kind = SoftDisconnectOutcome::Kind::SoftMarked;
    int seconds = 0;
    if (room.takeCountdownAnnouncement(now, seconds) &&
        room.hasRemainingConnected()) {
        outcome.messages.push_back(OutboundMessage{
            room.remainingConnectedHdl(),
            protocol::serializeOpponentDisconnectedJson(seconds)});
    }
    return outcome;
}

RebindOutcome RoomManager::tryRebind(const std::string& username,
                                     ConnectionHdl hdl, int rating) {
    RebindOutcome outcome;
    if (username.empty()) {
        return outcome;
    }

    const TimePoint now = std::chrono::steady_clock::now();
    for (auto& entry : rooms_) {
        MatchRoom& room = *entry.second;
        if (!room.hasSeatAwaitingReconnect()) {
            continue;
        }
        const SeatRebindInfo seat = room.tryRebindSeat(username, hdl, now);
        if (!seat.ok) {
            continue;
        }

        registry_.setAuthenticated(hdl, username, rating);
        registry_.setSeated(hdl, room.matchId(), seat.color);

        const auto events = room.session().drainEvents();
        outcome.ok = true;
        outcome.matchId = room.matchId();
        outcome.color = seat.color;
        outcome.messages.push_back(OutboundMessage{
            hdl, protocol::serializeAuthOkJson(username, rating, "player")});
        outcome.messages.push_back(
            OutboundMessage{hdl, protocol::serializeWelcomeJson(seat.color)});
        outcome.messages.push_back(OutboundMessage{
            hdl, protocol::serializeGameStateJson(room.session().engine(), events,
                                                  "ok", "rebind")});
        if (seat.hasOpponent) {
            outcome.messages.push_back(OutboundMessage{
                seat.opponentHdl, protocol::serializeOpponentReconnectedJson()});
        }
        return outcome;
    }
    return outcome;
}

RoomCommandResult RoomManager::handleSeatedCommand(ConnectionHdl hdl,
                                                   const std::string& line) {
    RoomCommandResult result;
    const ClientConn* client = registry_.getClient(hdl);
    if (client == nullptr || client->state != ClientState::Seated ||
        client->matchId < 0) {
        result.errorReason = "not_seated";
        return result;
    }

    auto roomIt = rooms_.find(client->matchId);
    if (roomIt == rooms_.end()) {
        result.errorReason = "match_gone";
        return result;
    }

    MatchRoom& room = *roomIt->second;
    if (room.hasSeatAwaitingReconnect()) {
        result.errorReason = "awaiting_reconnect";
        return result;
    }

    const SessionResult sessionResult =
        room.session().handleCommand(client->color, line);
    const std::string status = sessionResult.accepted ? "ok" : "rejected";
    appendBroadcast(room,
                    protocol::serializeGameStateJson(room.session().engine(),
                                                     sessionResult.events, status,
                                                     sessionResult.reason),
                    result.messages);
    return result;
}

std::vector<OutboundMessage> RoomManager::tickAll(int ms) {
    std::vector<OutboundMessage> out;
    const TimePoint now = std::chrono::steady_clock::now();
    std::vector<int> roomsToErase;

    for (auto& entry : rooms_) {
        MatchRoom& room = *entry.second;
        const int matchId = entry.first;

        if (room.hasSeatAwaitingReconnect()) {
            if (room.reconnectDeadlineExpired(now)) {
                if (room.hasRemainingConnected()) {
                    const char winner = room.remainingConnectedColor();
                    room.session().endGame(winner, "disconnect_timeout");
                    const auto events = room.session().drainEvents();
                    appendBroadcast(room,
                                    protocol::serializeGameStateJson(
                                        room.session().engine(), events, "ok",
                                        "disconnect_timeout"),
                                    out);
                    clearConnectedSeats(room);
                }
                roomsToErase.push_back(matchId);
                continue;
            }

            int seconds = 0;
            if (room.takeCountdownAnnouncement(now, seconds) &&
                room.hasRemainingConnected()) {
                out.push_back(OutboundMessage{
                    room.remainingConnectedHdl(),
                    protocol::serializeOpponentDisconnectedJson(seconds)});
            }
        }

        GameSession& session = room.session();
        const bool wasOver = session.engine().isGameOver();
        const bool hadMotion = !session.engine().activeMotions().empty();
        const bool hadRest = !session.engine().activeRests().empty();
        const SessionResult sessionResult = session.tick(ms);
        const bool hasMotion = !session.engine().activeMotions().empty();
        const bool hasRest = !session.engine().activeRests().empty();
        const bool nowOver = session.engine().isGameOver();

        if (!sessionResult.events.empty() || hadMotion || hadRest || hasMotion ||
            hasRest) {
            appendBroadcast(room,
                            protocol::serializeGameStateJson(
                                session.engine(), sessionResult.events, "ok",
                                "tick"),
                            out);
        }

        // King-capture (or other game-over) during soft-disconnect: one GameEnded
        // already published by session; cancel reconnect window and tear down.
        if (!wasOver && nowOver && room.hasSeatAwaitingReconnect()) {
            room.clearDisconnectDeadlines();
            clearConnectedSeats(room);
            roomsToErase.push_back(matchId);
        }
    }

    for (const int matchId : roomsToErase) {
        rooms_.erase(matchId);
    }
    return out;
}

void RoomManager::clear() {
    rooms_.clear();
}
