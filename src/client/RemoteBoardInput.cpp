#include "client/RemoteBoardInput.h"

#include "model/Board.h"
#include "protocol/CommandParser.h"
#include "rules/PieceRules.h"
#include "util/Logger.h"

#include <cctype>
#include <iostream>
#include <sstream>

namespace client {
namespace {

char normalizeSeatColor(char c) {
    const char upper = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (upper == 'W' || upper == 'B') {
        return upper;
    }
    return '?';
}

char tokenColor(const std::string& token) {
    if (token.size() != 2 || token == ".") {
        return '?';
    }
    return normalizeSeatColor(token[0]);
}

}  // namespace

RemoteBoardInput::RemoteBoardInput(WebSocketClient& client,
                                   RemoteStateSource& remote, Logger* logger)
    : client_(client), remote_(remote), logger_(logger) {}

void RemoteBoardInput::clearSelection() {
    hasSelection_ = false;
    selection_ = Position{};
}

std::string RemoteBoardInput::cellToken(const Position& cell) const {
    const GameSnapshot snap = remote_.getSnapshot();
    if (cell.row < 0 || cell.col < 0 ||
        cell.row >= static_cast<int>(snap.cells.size())) {
        return ".";
    }
    const std::vector<std::string>& row =
        snap.cells[static_cast<size_t>(cell.row)];
    if (cell.col >= static_cast<int>(row.size())) {
        return ".";
    }
    const std::string& token = row[static_cast<size_t>(cell.col)];
    return token.empty() ? "." : token;
}

bool RemoteBoardInput::cellHasPiece(const Position& cell) const {
    const std::string token = cellToken(cell);
    return !token.empty() && token != ".";
}

bool RemoteBoardInput::isOwnPiece(const Position& cell) const {
    const char seat = wireColor();
    if (seat == '?') {
        return false;
    }
    return tokenColor(cellToken(cell)) == seat;
}

bool RemoteBoardInput::isResting(const Position& cell) const {
    for (const RestView& rest : remote_.activeRests()) {
        if (rest.at == cell) {
            return true;
        }
    }
    return false;
}

char RemoteBoardInput::wireColor() const {
    return normalizeSeatColor(remote_.assignedColor());
}

int RemoteBoardInput::rowCount() const {
    return static_cast<int>(remote_.getSnapshot().cells.size());
}

bool RemoteBoardInput::hasActiveSelection() const {
    return hasSelection_;
}

Position RemoteBoardInput::selectedCell() const {
    return selection_;
}

std::set<Position> RemoteBoardInput::legalMovesFromSelection() const {
    if (!hasSelection_ || remote_.phase() != MatchPhase::Seated) {
        return {};
    }
    if (!cellHasPiece(selection_) || isResting(selection_)) {
        return {};
    }

    const GameSnapshot snap = remote_.getSnapshot();
    if (snap.cells.empty()) {
        return {};
    }

    try {
        const Board board(snap.cells);
        std::vector<AirborneOccupant> airborne;
        for (const MotionView& motion : remote_.activeMotions()) {
            if (motion.from == motion.to) {
                airborne.push_back(AirborneOccupant{motion.from, motion.piece});
            }
        }
        return ruleEngine_.legalMoves(board, selection_, airborne);
    } catch (const std::exception&) {
        return {};
    }
}

void RemoteBoardInput::handleClick(const view::MouseClick& click,
                                   const BoardMapper& mapper) {
    if (remote_.phase() != MatchPhase::Seated || wireColor() == '?') {
        return;
    }

    const std::optional<Position> cell = mapper.pixelToCell(click.x, click.y);
    if (!cell) {
        if (!click.is_double && hasSelection_) {
            clearSelection();
            if (logger_ != nullptr) {
                logger_->log(LogLevel::Info, "Input",
                             "Selection cleared (off board)");
            } else {
                std::cout << "Selection cleared (off board)\n";
            }
        }
        return;
    }

    // Double-click jump: self-contained gesture on own piece (no prior selection).
    if (click.is_double) {
        if (!isOwnPiece(*cell)) {
            return;
        }
        const std::string wire =
            protocol::formatWireJump(wireColor(), *cell, rowCount());
        clearSelection();
        if (wire.empty()) {
            if (logger_ != nullptr) {
                logger_->log(LogLevel::Warn, "Input", "Jump encoding failed");
            } else {
                std::cout << "Jump encoding failed\n";
            }
            return;
        }
        client_.send(wire);
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "Input", "Sent jump " + wire);
        } else {
            std::cout << "Sent jump " << wire << '\n';
        }
        return;
    }

    if (hasSelection_ && !cellHasPiece(selection_)) {
        clearSelection();
    }

    if (!hasSelection_) {
        if (!isOwnPiece(*cell)) {
            return;
        }
        selection_ = *cell;
        hasSelection_ = true;
        std::ostringstream oss;
        oss << "Selected piece at (" << cell->row << ", " << cell->col << ")";
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "Input", oss.str());
        } else {
            std::cout << oss.str() << '\n';
        }
        return;
    }

    if (*cell == selection_) {
        clearSelection();
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "Input", "Selection cleared");
        } else {
            std::cout << "Selection cleared\n";
        }
        return;
    }

    if (isOwnPiece(*cell)) {
        selection_ = *cell;
        hasSelection_ = true;
        std::ostringstream oss;
        oss << "Selected piece at (" << cell->row << ", " << cell->col << ")";
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Info, "Input", oss.str());
        } else {
            std::cout << oss.str() << '\n';
        }
        return;
    }

    const Position from = selection_;
    const int rows = rowCount();
    const std::string wire =
        protocol::formatWireMove(wireColor(), from, *cell, rows);
    clearSelection();
    if (wire.empty()) {
        if (logger_ != nullptr) {
            logger_->log(LogLevel::Warn, "Input", "Move encoding failed");
        } else {
            std::cout << "Move encoding failed\n";
        }
        return;
    }

    client_.send(wire);
    if (logger_ != nullptr) {
        logger_->log(LogLevel::Info, "Input", "Sent move " + wire);
    } else {
        std::cout << "Sent move " << wire << '\n';
    }
}

}  // namespace client
