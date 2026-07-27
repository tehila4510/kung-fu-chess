#ifndef PROTOCOL_COMMAND_PARSER_H
#define PROTOCOL_COMMAND_PARSER_H

#include "model/Position.h"
#include "realtime/RealTimeArbiter.h"

#include <optional>
#include <string>

namespace protocol {

enum class WireCommandKind {
    Move,
    Jump,
    Wait,
    State
};

struct WireCommand {
    WireCommandKind kind = WireCommandKind::State;
    char color = '?';
    Position from;
    Position to;
    int waitMs = 0;
    std::string raw;
};

struct ParseCommandResult {
    bool ok = false;
    std::string error;
    WireCommand command;
};

// Max meaningful single-step simulation on 8x8:
// max Chebyshev travel (7 cells * 1000ms/cell) + longest rest.
static constexpr int kMaxWireWaitMs =
    7 * 1000 + RealTimeArbiter::kLongRestMs;  // = 9500

// Client -> server plain text: WMe2e4, WJe2, WAIT 100, STATE
ParseCommandResult parseWireCommand(const std::string& line, int rowCount,
                                    int columnCount);

// Inverse of parseWireCommand move/jump forms. color must be 'W' or 'B'.
// Returns empty string if color/positions cannot be encoded.
std::string formatWireMove(char color, const Position& from, const Position& to,
                           int rowCount);
std::string formatWireJump(char color, const Position& at, int rowCount);

}  // namespace protocol

#endif
