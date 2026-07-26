#ifndef REMOTE_BOARD_INPUT_H
#define REMOTE_BOARD_INPUT_H

#include "client/RemoteStateSource.h"
#include "client/WebSocketClient.h"
#include "graphics/IBoardInput.h"
#include "rules/RuleEngine.h"

class Logger;

namespace client {

// Online seated board clicks: local selection + wire moves/jumps via WebSocketClient.
// Does not use Controller or a local GameEngine.
class RemoteBoardInput : public graphics::IBoardInput {
public:
    RemoteBoardInput(WebSocketClient& client, RemoteStateSource& remote,
                     Logger* logger = nullptr);

    void handleClick(const view::MouseClick& click,
                     const BoardMapper& mapper) override;
    bool hasActiveSelection() const override;
    Position selectedCell() const override;
    std::set<Position> legalMovesFromSelection() const override;

private:
    void clearSelection();
    std::string cellToken(const Position& cell) const;
    bool cellHasPiece(const Position& cell) const;
    bool isOwnPiece(const Position& cell) const;
    bool isResting(const Position& cell) const;
    char wireColor() const;
    int rowCount() const;

    WebSocketClient& client_;
    RemoteStateSource& remote_;
    Logger* logger_ = nullptr;
    RuleEngine ruleEngine_;
    bool hasSelection_ = false;
    Position selection_;
};

}  // namespace client

#endif
