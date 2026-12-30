#include "doctest.h"
#include "engine/GameEngine.h"
#include "io/BoardParser.h"
#include "protocol/StateDeserializer.h"
#include "protocol/StateSerializer.h"

#include <string>
#include <utility>

namespace {

GameEngine makeEngine() {
    BoardParseResult parsed =
        BoardParser().parseText("wR . . .\n. . . .\nbP . . .\n");
    REQUIRE(parsed.board.has_value());
    GameEngine engine;
    engine.setup(std::move(*parsed.board));
    return engine;
}

protocol::RemoteStatePayload roundTrip(const GameEngine& engine) {
    const protocol::RemoteMessage message = protocol::deserializeRemoteMessage(
        protocol::serializeGameStateJson(engine, {}, "ok", "tick"));
    REQUIRE(message.kind == protocol::RemoteMessageKind::State);
    return message.state;
}

// A state message with one motion and one rest carrying `durationField`.
protocol::RemoteStatePayload parseWithDuration(
    const std::string& durationField) {
    const protocol::RemoteMessage message = protocol::deserializeRemoteMessage(
        R"({"type":"state","board":[["."]],"motions":[{"piece":"wR")" +
        durationField + R"(}],"rests":[{"piece":"wR")" + durationField +
        R"(}]})");
    REQUIRE(message.state.motions.size() == 1);
    REQUIRE(message.state.rests.size() == 1);
    return message.state;
}

}  // namespace

TEST_CASE("State messages carry motion and rest durations") {
    GameEngine engine = makeEngine();
    REQUIRE(engine.requestMove({0, 0}, {0, 3}).is_accepted);

    const protocol::RemoteStatePayload moving = roundTrip(engine);
    REQUIRE(moving.motions.size() == 1);
    CHECK(moving.motions[0].durationMs == 3000);

    engine.wait(3000);
    const protocol::RemoteStatePayload resting = roundTrip(engine);
    REQUIRE(resting.rests.size() == 1);
    CHECK(resting.rests[0].durationMs == 2500);
}

TEST_CASE("A missing or invalid duration is read as zero") {
    for (const std::string field :
         {"", R"(,"durationMs":-5)", R"(,"durationMs":0)",
          R"(,"durationMs":"2000")", R"(,"durationMs":1.5)",
          R"(,"durationMs":null)"}) {
        CAPTURE(field);
        const protocol::RemoteStatePayload state = parseWithDuration(field);
        CHECK(state.motions[0].durationMs == 0);
        CHECK(state.rests[0].durationMs == 0);
    }
}
