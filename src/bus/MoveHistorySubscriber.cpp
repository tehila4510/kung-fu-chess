#include "bus/MoveHistorySubscriber.h"

#include "bus/GameEvent.h"

#include <iomanip>
#include <sstream>
#include <unordered_map>

namespace {

const std::unordered_map<char, const char*>& pieceNamesByKind() {
    static const std::unordered_map<char, const char*> kNames = {
        {'K', "King"},
        {'Q', "Queen"},
        {'R', "Rook"},
        {'B', "Bishop"},
        {'N', "Knight"},
        {'P', "Pawn"},
    };
    return kNames;
}

const char* pieceKindName(char kind) {
    const auto& names = pieceNamesByKind();
    const auto it = names.find(kind);
    return (it != names.end()) ? it->second : "Piece";
}

std::string pieceDisplayName(const std::string& token) {
    if (token.size() != 2) {
        return token.empty() ? "Piece" : token;
    }
    return pieceKindName(token[1]);
}

std::string formatTimeSeconds(long long timeMs) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(1)
        << (static_cast<double>(timeMs) / 1000.0) << 's';
    return oss.str();
}

}  // namespace

const std::vector<MoveHistoryEntry>& MoveHistorySubscriber::whiteEntries() const {
    return white_;
}

const std::vector<MoveHistoryEntry>& MoveHistorySubscriber::blackEntries() const {
    return black_;
}

int MoveHistorySubscriber::whiteScore() const {
    return whiteScore_;
}

int MoveHistorySubscriber::blackScore() const {
    return blackScore_;
}

void MoveHistorySubscriber::clear() {
    white_.clear();
    black_.clear();
    whiteScore_ = 0;
    blackScore_ = 0;
}

void MoveHistorySubscriber::append(MoveHistoryEntry entry) {
    std::vector<MoveHistoryEntry>& side =
        (entry.color == 'B') ? black_ : white_;
    side.push_back(std::move(entry));
    while (side.size() > kMaxEntriesPerSide) {
        side.erase(side.begin());
    }
}

std::string MoveHistorySubscriber::formatEntry(const MoveHistoryEntry& entry) {
    std::ostringstream oss;
    oss << formatTimeSeconds(entry.timeMs) << "  ";
    if (entry.isCapture) {
        const int points = capturePoints(entry.capturedPiece);
        oss << "capture " << entry.capturedPiece << " +" << points;
        if (!entry.to.empty()) {
            oss << " on " << entry.to;
        }
        return oss.str();
    }
    if (entry.isJump) {
        oss << "JUMP " << pieceDisplayName(entry.piece);
        if (!entry.from.empty()) {
            oss << ' ' << entry.from;
        }
        return oss.str();
    }
    oss << pieceDisplayName(entry.piece);
    if (!entry.from.empty() && !entry.to.empty()) {
        oss << ' ' << entry.from << '-' << entry.to;
    }
    return oss.str();
}

void MoveHistorySubscriber::onEvent(const GameEvent& event) {
    if (event.type == GameEventType::GameEnded) {
        clear();
        return;
    }

    if (event.type == GameEventType::ScoreUpdated) {
        whiteScore_ = event.whiteScore;
        blackScore_ = event.blackScore;
        return;
    }

    if (event.type == GameEventType::MoveMade ||
        event.type == GameEventType::JumpMade) {
        MoveHistoryEntry entry;
        entry.color = event.color;
        entry.timeMs = event.timeMs;
        entry.piece = event.piece;
        entry.from = event.from;
        entry.to = event.to;
        entry.isJump = (event.type == GameEventType::JumpMade);
        append(std::move(entry));
        return;
    }

    if (event.type == GameEventType::PieceCaptured) {
        MoveHistoryEntry entry;
        entry.color = event.color;
        entry.timeMs = event.timeMs;
        entry.piece = event.piece;
        entry.to = event.to;
        entry.isCapture = true;
        entry.capturedPiece = event.capturedPiece;
        append(std::move(entry));
    }
}
