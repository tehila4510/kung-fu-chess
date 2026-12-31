#ifndef REMOTE_STATE_SOURCE_H
#define REMOTE_STATE_SOURCE_H

#include "bus/EventBus.h"
#include "client/InboundMessageQueue.h"
#include "graphics/IFrameStateSource.h"
#include "model/GameSnapshot.h"
#include "realtime/MotionView.h"
#include "realtime/RestView.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <thread>
#include <vector>

class Logger;

namespace client {

class WebSocketClient;

enum class MatchPhase {
    Lobby,
    Searching,
    WaitingInRoom,
    Seated,
    OpponentDisconnected,
    Reconnecting,
    Disconnected
};

struct InternalErrorContext {
    bool wasSeated = false;
    int matchId = -1;
};

// Online frame source: drains the inbound queue inside advance() and caches DTOs.
class RemoteStateSource : public graphics::IFrameStateSource {
public:
    explicit RemoteStateSource(InboundMessageQueue& inbound);
    ~RemoteStateSource() override;

    void setIdentity(const std::string& username, int rating);
    void configureReconnect(WebSocketClient& client, std::string host,
                            std::uint16_t port, std::string password);
    // When set, deserialized state events are published for history/sound HUD.
    void setEventBus(EventBus* bus);
    void setLogger(Logger* logger);

    void advance(int dtMs) override;
    GameSnapshot getSnapshot() const override;
    std::vector<MotionView> activeMotions() const override;
    std::vector<RestView> activeRests() const override;
    bool isGameOver() const override;

    MatchPhase phase() const;
    char assignedColor() const;
    const std::string& username() const;
    int rating() const;
    const std::string& statusLine() const;
    const std::string& bannerText() const;
    const std::string& roomCode() const;
    const std::string& whiteUsername() const;
    int whiteRating() const;
    const std::string& blackUsername() const;
    int blackRating() const;
    bool isPlayVisible() const;
    bool isRoomEntryVisible() const;
    bool isLeaveRoomVisible() const;
    // True for seated players (W/B), including OpponentDisconnected; false for spectators.
    bool requiresLeaveConfirmation() const;
    bool isSpectating() const;
    void notePlayRequested();

    bool hasPendingInternalError() const;
    InternalErrorContext pendingInternalError() const;
    void clearPendingInternalError();
    bool hasPendingResignConfirm() const;
    void setPendingResignConfirm();
    void clearPendingResignConfirm();
    // Closes the WebSocket and returns to lobby; does not auto-reconnect.
    void userInitiatedDisconnect();

private:
    void applyMessage(const std::string& raw);
    void enterLobbyStatus();
    // Names the winner on the final screen; ownColor is '?' for a viewer.
    void showResult(char winner, char ownColor, const std::string& reason);
    void clearBoardCache();
    void beginAutoReconnect();
    void reconnectWorker();
    void applyOpponentDisconnected(int secondsRemaining);
    void applyOpponentReconnected();

    InboundMessageQueue& inbound_;
    WebSocketClient* client_ = nullptr;
    EventBus* bus_ = nullptr;
    Logger* logger_ = nullptr;
    std::string host_;
    std::uint16_t port_ = 0;
    std::string username_;
    std::string password_;
    int rating_ = 0;
    MatchPhase phase_ = MatchPhase::Lobby;
    char assignedColor_ = '?';
    std::string statusLine_;
    std::string bannerText_;
    std::string roomCode_;
    std::string whiteUsername_;
    int whiteRating_ = 0;
    std::string blackUsername_;
    int blackRating_ = 0;
    int opponentSecondsRemaining_ = 0;
    std::optional<InternalErrorContext> pendingInternalError_;
    bool pendingResignConfirm_ = false;

    GameSnapshot snapshot_;
    std::vector<MotionView> motions_;
    std::vector<RestView> rests_;

    std::thread reconnectThread_;
    std::atomic<bool> reconnectRunning_{false};
};

}  // namespace client

#endif
