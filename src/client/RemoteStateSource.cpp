#include "client/RemoteStateSource.h"

#include "client/ViewExtrapolator.h"
#include "client/WebSocketClient.h"
#include "protocol/StateDeserializer.h"
#include "util/Logger.h"

#include <iostream>
#include <stdexcept>
#include <utility>

namespace client {

RemoteStateSource::RemoteStateSource(InboundMessageQueue& inbound)
    : inbound_(inbound) {
    clearBoardCache();
    enterLobbyStatus();
}

RemoteStateSource::~RemoteStateSource() {
    if (reconnectThread_.joinable()) {
        reconnectThread_.join();
    }
}

void RemoteStateSource::setIdentity(const std::string& username, int rating) {
    username_ = username;
    rating_ = rating;
    enterLobbyStatus();
}

void RemoteStateSource::configureReconnect(WebSocketClient& client,
                                           std::string host, std::uint16_t port,
                                           std::string password) {
    client_ = &client;
    host_ = std::move(host);
    port_ = port;
    password_ = std::move(password);
}

void RemoteStateSource::setEventBus(EventBus* bus) {
    bus_ = bus;
}

void RemoteStateSource::setLogger(Logger* logger) {
    logger_ = logger;
}

void RemoteStateSource::advance(int dtMs) {
    // Before reading new messages: a fresh server state already includes this
    // time. A finished game stays as the server left it.
    if (!snapshot_.gameOver) {
        extrapolateViews(motions_, rests_, dtMs);
    }
    const std::vector<std::string> messages = inbound_.drain();
    for (const std::string& raw : messages) {
        applyMessage(raw);
    }
}

GameSnapshot RemoteStateSource::getSnapshot() const {
    return snapshot_;
}

std::vector<MotionView> RemoteStateSource::activeMotions() const {
    return motions_;
}

std::vector<RestView> RemoteStateSource::activeRests() const {
    return rests_;
}

bool RemoteStateSource::isGameOver() const {
    return snapshot_.gameOver;
}

MatchPhase RemoteStateSource::phase() const {
    return phase_;
}

char RemoteStateSource::assignedColor() const {
    return assignedColor_;
}

const std::string& RemoteStateSource::username() const {
    return username_;
}

int RemoteStateSource::rating() const {
    return rating_;
}

const std::string& RemoteStateSource::statusLine() const {
    return statusLine_;
}

const std::string& RemoteStateSource::bannerText() const {
    return bannerText_;
}

const std::string& RemoteStateSource::roomCode() const {
    return roomCode_;
}

const std::string& RemoteStateSource::whiteUsername() const {
    return whiteUsername_;
}

int RemoteStateSource::whiteRating() const {
    return whiteRating_;
}

const std::string& RemoteStateSource::blackUsername() const {
    return blackUsername_;
}

int RemoteStateSource::blackRating() const {
    return blackRating_;
}

bool RemoteStateSource::isPlayVisible() const {
    return phase_ == MatchPhase::Lobby || phase_ == MatchPhase::Disconnected;
}

bool RemoteStateSource::isRoomEntryVisible() const {
    return isPlayVisible();
}

bool RemoteStateSource::isLeaveRoomVisible() const {
    return phase_ == MatchPhase::WaitingInRoom ||
           phase_ == MatchPhase::Seated ||
           phase_ == MatchPhase::OpponentDisconnected;
}

bool RemoteStateSource::isSpectating() const {
    return phase_ == MatchPhase::Seated && assignedColor_ == '?';
}

bool RemoteStateSource::requiresLeaveConfirmation() const {
    if (phase_ == MatchPhase::OpponentDisconnected) {
        return true;
    }
    return phase_ == MatchPhase::Seated && assignedColor_ != '?';
}

void RemoteStateSource::notePlayRequested() {
    if (phase_ == MatchPhase::Lobby || phase_ == MatchPhase::Disconnected) {
        phase_ = MatchPhase::Searching;
        bannerText_.clear();
        roomCode_.clear();
        whiteUsername_.clear();
        whiteRating_ = 0;
        blackUsername_.clear();
        blackRating_ = 0;
        statusLine_ = "Searching for opponent...";
    }
}

bool RemoteStateSource::hasPendingInternalError() const {
    return pendingInternalError_.has_value();
}

InternalErrorContext RemoteStateSource::pendingInternalError() const {
    if (pendingInternalError_.has_value()) {
        return *pendingInternalError_;
    }
    return InternalErrorContext{};
}

void RemoteStateSource::clearPendingInternalError() {
    pendingInternalError_.reset();
}

bool RemoteStateSource::hasPendingResignConfirm() const {
    return pendingResignConfirm_;
}

void RemoteStateSource::setPendingResignConfirm() {
    pendingResignConfirm_ = true;
}

void RemoteStateSource::clearPendingResignConfirm() {
    pendingResignConfirm_ = false;
}

void RemoteStateSource::userInitiatedDisconnect() {
    pendingInternalError_.reset();
    pendingResignConfirm_ = false;
    if (client_ != nullptr) {
        client_->close();
    }
    enterLobbyStatus();
    statusLine_ = "Disconnected. Click Play or Room.";
}

void RemoteStateSource::clearBoardCache() {
    snapshot_ = GameSnapshot{};
    snapshot_.gameOver = false;
    motions_.clear();
    rests_.clear();
}

void RemoteStateSource::enterLobbyStatus() {
    phase_ = MatchPhase::Lobby;
    assignedColor_ = '?';
    bannerText_.clear();
    roomCode_.clear();
    whiteUsername_.clear();
    whiteRating_ = 0;
    blackUsername_.clear();
    blackRating_ = 0;
    opponentSecondsRemaining_ = 0;
    pendingResignConfirm_ = false;
    clearBoardCache();
    statusLine_ = "Connected as " + username_ + ", rating " +
                  std::to_string(rating_) + ". Click Play or Room.";
}

void RemoteStateSource::showResult(char winner, char ownColor,
                                   const std::string& reason) {
    if (winner != 'W' && winner != 'B') {
        return;
    }
    const std::string color = winner == 'W' ? "White" : "Black";
    if (ownColor == 'W' || ownColor == 'B') {
        const bool won = ownColor == winner;
        bannerText_ = won ? "YOU WIN" : "YOU LOSE";
        // Resignation and timeout already have their own wording.
        if (reason != "you_resigned" && reason != "opponent_resigned" &&
            reason != "disconnect_timeout") {
            statusLine_ = std::string(won ? "You win!" : "You lose.") +
                          " Click Play for a new match.";
        }
        return;
    }
    bannerText_ = winner == 'W' ? "WHITE WINS" : "BLACK WINS";
    const std::string& name = winner == 'W' ? whiteUsername_ : blackUsername_;
    statusLine_ = name.empty() ? color : name + " (" + color + ")";
    statusLine_ += " wins";
    if (reason == "player_resigned") {
        statusLine_ += " by resignation";
    } else if (reason == "disconnect_timeout") {
        statusLine_ += " by disconnect timeout";
    }
    statusLine_ += ". Click Play or Room.";
}

void RemoteStateSource::applyOpponentDisconnected(int secondsRemaining) {
    phase_ = MatchPhase::OpponentDisconnected;
    opponentSecondsRemaining_ = secondsRemaining;
    bannerText_ = "Opponent disconnected — resign in " +
                  std::to_string(secondsRemaining) + "s";
    statusLine_ = bannerText_;
}

void RemoteStateSource::applyOpponentReconnected() {
    phase_ = MatchPhase::Seated;
    opponentSecondsRemaining_ = 0;
    bannerText_.clear();
    statusLine_ = "Playing as " + std::string(1, assignedColor_);
}

void RemoteStateSource::beginAutoReconnect() {
    if (client_ == nullptr || username_.empty() || password_.empty()) {
        phase_ = MatchPhase::Disconnected;
        bannerText_ = "Disconnected from server";
        statusLine_ = "Disconnected. Restart the client to reconnect.";
        return;
    }
    if (reconnectRunning_.exchange(true)) {
        return;
    }

    phase_ = MatchPhase::Reconnecting;
    bannerText_ = "Reconnecting...";
    statusLine_ = "Reconnecting...";

    if (reconnectThread_.joinable()) {
        reconnectThread_.join();
    }
    reconnectThread_ = std::thread([this] { reconnectWorker(); });
}

void RemoteStateSource::reconnectWorker() {
    try {
        client_->connect(host_, port_);
        // Server accepts AUTH while PendingAuth; do not drain the inbound queue
        // here (the render thread owns applyMessage via advance).
        client_->send("AUTH " + username_ + " " + password_);
    } catch (const std::exception& ex) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Error, "Reconnect",
                         std::string("Seat resume reconnect failed: ") +
                             ex.what(),
                         std::cerr);
        } else {
            std::cerr << "Seat resume reconnect failed: " << ex.what() << '\n';
        }
        inbound_.push(R"({"type":"disconnected","reason":"reconnect_failed"})");
    }
    reconnectRunning_ = false;
}

void RemoteStateSource::applyMessage(const std::string& raw) {
    const protocol::RemoteMessage message =
        protocol::deserializeRemoteMessage(raw);

    switch (message.kind) {
        case protocol::RemoteMessageKind::Searching:
            phase_ = MatchPhase::Searching;
            bannerText_.clear();
            roomCode_.clear();
            statusLine_ = "Searching for opponent...";
            break;
        case protocol::RemoteMessageKind::RoomWaiting:
            phase_ = MatchPhase::WaitingInRoom;
            roomCode_ = message.roomWaiting.code;
            whiteUsername_.clear();
            whiteRating_ = 0;
            blackUsername_.clear();
            blackRating_ = 0;
            bannerText_ = "Room code: " + roomCode_;
            statusLine_ = "Room code: " + roomCode_ +
                          " — waiting. Click LEAVE (left panel) to cancel.";
            break;
        case protocol::RemoteMessageKind::RoomLeft:
            enterLobbyStatus();
            statusLine_ = "Left room. Click Play or Room.";
            break;
        case protocol::RemoteMessageKind::Welcome:
            assignedColor_ = message.welcome.color;
            phase_ = MatchPhase::Seated;
            bannerText_.clear();
            roomCode_.clear();
            opponentSecondsRemaining_ = 0;
            whiteUsername_ = message.welcome.whiteUsername;
            whiteRating_ = message.welcome.whiteRating;
            blackUsername_ = message.welcome.blackUsername;
            blackRating_ = message.welcome.blackRating;
            statusLine_ = "Seated as " + std::string(1, assignedColor_) +
                          ". Waiting for board...";
            if (client_ != nullptr && !message.welcome.roomId.empty() &&
                !message.welcome.sessionTicket.empty()) {
                client_->send("BIND_ROOM " + message.welcome.roomId + " " +
                              message.welcome.sessionTicket);
                statusLine_ = "Seated as " + std::string(1, assignedColor_) +
                              ". Binding room...";
            }
            break;
        case protocol::RemoteMessageKind::RoomBound:
            if (logger_ != nullptr) {
                logger_->log(LogLevel::Info, "Session",
                             "Room bound: " + message.welcome.roomId);
            }
            statusLine_ = "Seated as " + std::string(1, assignedColor_) +
                          ". Room bound.";
            break;
        case protocol::RemoteMessageKind::State: {
            // The branches below clear the colour when the match is over.
            const char ownColor = assignedColor_;
            const bool keepOpponentBanner =
                phase_ == MatchPhase::OpponentDisconnected &&
                !message.state.gameOver;
            if (!keepOpponentBanner) {
                phase_ = MatchPhase::Seated;
                bannerText_.clear();
            }
            snapshot_ = message.state.snapshot;
            motions_ = message.state.motions;
            rests_ = message.state.rests;
            if (message.state.hasRatings) {
                whiteRating_ = message.state.whiteRating;
                blackRating_ = message.state.blackRating;
                if (assignedColor_ == 'W') {
                    rating_ = whiteRating_;
                } else if (assignedColor_ == 'B') {
                    rating_ = blackRating_;
                }
            }
            if (message.state.status == "rejected") {
                const std::string& reason = message.state.reason.empty()
                                                ? "unknown"
                                                : message.state.reason;
                statusLine_ = "Move rejected: " + reason;
            } else if (keepOpponentBanner) {
                statusLine_ = bannerText_;
            } else {
                statusLine_ = "Playing as " + std::string(1, assignedColor_);
                if (snapshot_.gameOver) {
                    statusLine_ += " — GAME OVER";
                }
            }
            if (snapshot_.gameOver &&
                message.state.reason == "disconnect_timeout") {
                phase_ = MatchPhase::Disconnected;
                assignedColor_ = '?';
                bannerText_ = "GAME OVER";
                statusLine_ =
                    "Opponent resigned (disconnect timeout). Click Play for a new match.";
            } else if (snapshot_.gameOver &&
                       message.state.reason == "you_resigned") {
                phase_ = MatchPhase::Lobby;
                assignedColor_ = '?';
                opponentSecondsRemaining_ = 0;
                bannerText_ = "GAME OVER";
                statusLine_ = "You resigned. Click Play for a new match.";
            } else if (snapshot_.gameOver &&
                       message.state.reason == "opponent_resigned") {
                phase_ = MatchPhase::Lobby;
                assignedColor_ = '?';
                opponentSecondsRemaining_ = 0;
                bannerText_ = "GAME OVER";
                statusLine_ =
                    "Opponent resigned — you win! Click Play for a new match.";
            } else if (snapshot_.gameOver &&
                       message.state.reason == "player_resigned") {
                phase_ = MatchPhase::Lobby;
                assignedColor_ = '?';
                opponentSecondsRemaining_ = 0;
                bannerText_ = "GAME OVER";
                statusLine_ = "Match ended (resignation). Click Play or Room.";
            } else if (snapshot_.gameOver &&
                       phase_ != MatchPhase::OpponentDisconnected) {
                phase_ = MatchPhase::Lobby;
                assignedColor_ = '?';
                opponentSecondsRemaining_ = 0;
                bannerText_ = "GAME OVER";
                statusLine_ = "Game over. Click Play for a new match.";
            }
            if (snapshot_.gameOver) {
                for (const GameEvent& event : message.state.events) {
                    if (event.type == GameEventType::GameEnded) {
                        showResult(event.color, ownColor, message.state.reason);
                    }
                }
            }
            if (bus_ != nullptr) {
                for (const GameEvent& event : message.state.events) {
                    bus_->publish(event);
                }
            }
            break;
        }
        case protocol::RemoteMessageKind::OpponentDisconnected:
            applyOpponentDisconnected(
                message.opponentDisconnected.secondsRemaining);
            break;
        case protocol::RemoteMessageKind::OpponentReconnected:
            applyOpponentReconnected();
            break;
        case protocol::RemoteMessageKind::Error:
            if (message.reason == "internal_error" && message.recoverable) {
                pendingInternalError_ = InternalErrorContext{
                    message.wasSeated, message.errorMatchId};
                if (logger_ != nullptr) {
                    logger_->log(LogLevel::Warn, "Server",
                                 "Recoverable internal_error from server");
                } else {
                    std::cerr << "Recoverable internal_error from server\n";
                }
                break;
            }
            if (message.reason == "match_not_found") {
                phase_ = MatchPhase::Lobby;
                clearBoardCache();
                bannerText_.clear();
                roomCode_.clear();
                statusLine_ = "No match found. Click Play to try again.";
            } else if (message.reason == "match_gone") {
                // It follows the final state: keep that screen and its result.
                if (snapshot_.gameOver && (phase_ == MatchPhase::Lobby ||
                                           phase_ == MatchPhase::Disconnected)) {
                    break;
                }
                enterLobbyStatus();
                statusLine_ = "Match ended. Click Play or Room.";
            } else if (message.reason == "awaiting_reconnect") {
                statusLine_ = "Match frozen — waiting for opponent to reconnect.";
            } else if (message.reason == "not_seated" &&
                       phase_ == MatchPhase::WaitingInRoom) {
                statusLine_ = "Error: " + message.reason;
            } else if (message.reason == "already_in_room" &&
                       phase_ == MatchPhase::WaitingInRoom) {
                statusLine_ = "Already waiting in a room.";
            } else if (phase_ == MatchPhase::Lobby ||
                       phase_ == MatchPhase::Disconnected) {
                statusLine_ = "Error: " + message.reason;
            } else {
                statusLine_ = "Error: " + message.reason;
            }
            if (!message.reason.empty()) {
                if (logger_ != nullptr) {
                    logger_->log(LogLevel::Warn, "Server",
                                 "Server error: " + message.reason);
                } else {
                    std::cerr << "Server error: " << message.reason << '\n';
                }
            }
            break;
        case protocol::RemoteMessageKind::Disconnected:
            if (phase_ == MatchPhase::Seated ||
                phase_ == MatchPhase::OpponentDisconnected ||
                phase_ == MatchPhase::Reconnecting) {
                if (message.reason == "reconnect_failed") {
                    phase_ = MatchPhase::Disconnected;
                    clearBoardCache();
                    assignedColor_ = '?';
                    bannerText_ = "Reconnect failed";
                    statusLine_ =
                        "Could not resume seat. Click Play for a new match, or restart.";
                } else {
                    beginAutoReconnect();
                }
            } else {
                phase_ = MatchPhase::Disconnected;
                clearBoardCache();
                assignedColor_ = '?';
                bannerText_ = "Disconnected from server";
                statusLine_ =
                    "Disconnected. Click Play when reconnected, or restart.";
            }
            break;
        case protocol::RemoteMessageKind::AuthOk:
            // Reconnect path: identity refresh; seat restore follows welcome/state.
            if (!message.authOk.username.empty()) {
                username_ = message.authOk.username;
            }
            rating_ = message.authOk.rating;
            if (phase_ == MatchPhase::Reconnecting) {
                statusLine_ = "Reconnected — resuming seat...";
            }
            break;
        default:
            break;
    }
}

}  // namespace client
