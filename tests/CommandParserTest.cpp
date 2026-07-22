#include "doctest.h"
#include "protocol/CommandParser.h"

#include "model/Position.h"

using protocol::WireCommandKind;
using protocol::formatWireJump;
using protocol::formatWireMove;
using protocol::parseWireCommand;

namespace {

constexpr int kRows = 8;
constexpr int kCols = 8;

// Algebraic e2 / e4 on an 8x8 board (rank 1 = bottom row).
const Position kE2{6, 4};
const Position kE4{4, 4};
const Position kA1{7, 0};
const Position kH8{0, 7};

}  // namespace

TEST_CASE("formatWireMove encodes color and squares") {
    SUBCASE("white e2 to e4") {
        CHECK(formatWireMove('W', kE2, kE4, kRows) == "WMe2e4");
    }

    SUBCASE("black a1 to h8") {
        CHECK(formatWireMove('B', kA1, kH8, kRows) == "BMa1h8");
    }
}

TEST_CASE("formatWireJump encodes color and square") {
    SUBCASE("white jump on e2") {
        CHECK(formatWireJump('W', kE2, kRows) == "WJe2");
    }

    SUBCASE("black jump on a1") {
        CHECK(formatWireJump('B', kA1, kRows) == "BJa1");
    }
}

TEST_CASE("formatWireMove round-trips through parseWireCommand") {
    const std::string wire = formatWireMove('W', kE2, kE4, kRows);
    REQUIRE(wire == "WMe2e4");

    const auto parsed = parseWireCommand(wire, kRows, kCols);
    REQUIRE(parsed.ok);
    CHECK(parsed.command.kind == WireCommandKind::Move);
    CHECK(parsed.command.color == 'W');
    CHECK(parsed.command.from == kE2);
    CHECK(parsed.command.to == kE4);
}

TEST_CASE("formatWireJump round-trips through parseWireCommand") {
    const std::string wire = formatWireJump('B', kE2, kRows);
    REQUIRE(wire == "BJe2");

    const auto parsed = parseWireCommand(wire, kRows, kCols);
    REQUIRE(parsed.ok);
    CHECK(parsed.command.kind == WireCommandKind::Jump);
    CHECK(parsed.command.color == 'B');
    CHECK(parsed.command.from == kE2);
    CHECK(parsed.command.to == kE2);
}
