#ifndef IBOARD_INPUT_H
#define IBOARD_INPUT_H

#include "input/BoardMapper.h"
#include "model/Position.h"
#include "view/Img.h"

#include <set>

namespace graphics {

// Board click handling. Online injects RemoteBoardInput (Play is separate).
class IBoardInput {
public:
    virtual ~IBoardInput() = default;

    virtual void handleClick(const view::MouseClick& click,
                             const BoardMapper& mapper) = 0;
    virtual bool hasActiveSelection() const = 0;
    virtual Position selectedCell() const = 0;
    // Empty for online / NoOp — legal-move overlays omitted when empty.
    virtual std::set<Position> legalMovesFromSelection() const = 0;
};

class NoOpBoardInput : public IBoardInput {
public:
    void handleClick(const view::MouseClick& click,
                     const BoardMapper& mapper) override;
    bool hasActiveSelection() const override;
    Position selectedCell() const override;
    std::set<Position> legalMovesFromSelection() const override;
};

}  // namespace graphics

#endif
