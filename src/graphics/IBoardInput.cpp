#include "graphics/IBoardInput.h"

namespace graphics {

void NoOpBoardInput::handleClick(const view::MouseClick&, const BoardMapper&) {}

bool NoOpBoardInput::hasActiveSelection() const {
    return false;
}

Position NoOpBoardInput::selectedCell() const {
    return Position{};
}

std::set<Position> NoOpBoardInput::legalMovesFromSelection() const {
    return {};
}

}  // namespace graphics
