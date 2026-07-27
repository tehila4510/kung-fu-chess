#include "doctest.h"
#include "bus/GameEvent.h"
#include "bus/MoveHistorySubscriber.h"

TEST_CASE("MoveHistorySubscriber clears on GameEnded") {
    MoveHistorySubscriber history;

    GameEvent move;
    move.type = GameEventType::MoveMade;
    move.color = 'W';
    move.piece = "wP";
    move.from = "b2";
    move.to = "b4";
    history.onEvent(move);

    GameEvent score;
    score.type = GameEventType::ScoreUpdated;
    score.whiteScore = 0;
    score.blackScore = 1;
    history.onEvent(score);

    CHECK(history.whiteEntries().size() == 1);
    CHECK(history.blackScore() == 1);

    GameEvent ended;
    ended.type = GameEventType::GameEnded;
    ended.color = 'B';
    ended.reason = "player_resigned";
    history.onEvent(ended);

    CHECK(history.whiteEntries().empty());
    CHECK(history.blackEntries().empty());
    CHECK(history.whiteScore() == 0);
    CHECK(history.blackScore() == 0);
}
