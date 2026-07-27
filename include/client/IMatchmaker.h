#ifndef IMATCHMAKER_H
#define IMATCHMAKER_H

#include <string>

namespace client {

// Lobby collaborator: Play + Rooms. Injected once; NoOp offline, Ws online.
class IMatchmaker {
public:
    virtual ~IMatchmaker() = default;

    virtual void requestPlay() = 0;
    virtual bool isPlayVisible() const = 0;
    virtual bool isRoomEntryVisible() const = 0;
    virtual bool isLeaveRoomVisible() const = 0;
    virtual void requestCreateRoom(const std::string& codeOrEmpty) = 0;
    virtual void requestJoinRoom(const std::string& code) = 0;
    virtual void requestLeaveRoom() = 0;
    virtual void processPendingDialogs() = 0;
    virtual std::string statusLine() const = 0;
    virtual std::string bannerText() const = 0;
    // Empty names when not in a match (lobby / offline).
    virtual std::string whiteSeatName() const = 0;
    virtual int whiteSeatRating() const = 0;
    virtual std::string blackSeatName() const = 0;
    virtual int blackSeatRating() const = 0;
};

class NoOpMatchmaker : public IMatchmaker {
public:
    void requestPlay() override;
    bool isPlayVisible() const override;
    bool isRoomEntryVisible() const override;
    bool isLeaveRoomVisible() const override;
    void requestCreateRoom(const std::string& codeOrEmpty) override;
    void requestJoinRoom(const std::string& code) override;
    void requestLeaveRoom() override;
    void processPendingDialogs() override;
    std::string statusLine() const override;
    std::string bannerText() const override;
    std::string whiteSeatName() const override;
    int whiteSeatRating() const override;
    std::string blackSeatName() const override;
    int blackSeatRating() const override;
};

class WebSocketClient;
class RemoteStateSource;

class WsMatchmaker : public IMatchmaker {
public:
    WsMatchmaker(WebSocketClient& client, RemoteStateSource& remote);

    void requestPlay() override;
    bool isPlayVisible() const override;
    bool isRoomEntryVisible() const override;
    bool isLeaveRoomVisible() const override;
    void requestCreateRoom(const std::string& codeOrEmpty) override;
    void requestJoinRoom(const std::string& code) override;
    void requestLeaveRoom() override;
    void processPendingDialogs() override;
    std::string statusLine() const override;
    std::string bannerText() const override;
    std::string whiteSeatName() const override;
    int whiteSeatRating() const override;
    std::string blackSeatName() const override;
    int blackSeatRating() const override;

private:
    WebSocketClient& client_;
    RemoteStateSource& remote_;
};

}  // namespace client

#endif
