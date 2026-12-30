#include "doctest.h"
#include "client/InboundMessageQueue.h"
#include "client/RemoteStateSource.h"
#include "client/ViewExtrapolator.h"

#include <string>
#include <vector>

namespace {

MotionView motion(double progress, int durationMs) {
    MotionView view;
    view.piece = "wR";
    view.progress = progress;
    view.durationMs = durationMs;
    return view;
}

RestView rest(double remaining, int durationMs) {
    RestView view;
    view.piece = "wR";
    view.remaining = remaining;
    view.durationMs = durationMs;
    return view;
}

// A state message with one 2000 ms motion and one 1000 ms rest.
std::string stateJson(const std::string& gameOver, const std::string& progress) {
    return R"({"type":"state","gameOver":)" + gameOver +
           R"(,"board":[["."]],"motions":[{"piece":"wR","progress":)" +
           progress +
           R"(,"durationMs":2000}],"rests":[{"piece":"bP","remaining":1.0,)"
           R"("durationMs":1000}]})";
}

}  // namespace

TEST_CASE("extrapolateViews advances motions and rests") {
    std::vector<MotionView> motions{motion(0.25, 2000)};
    std::vector<RestView> rests{rest(0.5, 2500)};

    SUBCASE("by the share of their duration") {
        client::extrapolateViews(motions, rests, 500);
        CHECK(motions[0].progress == doctest::Approx(0.5));
        REQUIRE(rests.size() == 1);
        CHECK(rests[0].remaining == doctest::Approx(0.3));
    }

    SUBCASE("a motion stops at its destination and stays listed") {
        client::extrapolateViews(motions, rests, 10000);
        REQUIRE(motions.size() == 1);
        CHECK(motions[0].progress == 1.0);
    }

    SUBCASE("a finished rest is removed") {
        client::extrapolateViews(motions, rests, 1250);
        CHECK(rests.empty());
    }

    SUBCASE("no time or negative time changes nothing") {
        client::extrapolateViews(motions, rests, 0);
        client::extrapolateViews(motions, rests, -50);
        CHECK(motions[0].progress == 0.25);
        REQUIRE(rests.size() == 1);
        CHECK(rests[0].remaining == 0.5);
    }
}

TEST_CASE("extrapolateViews leaves unknown durations alone") {
    std::vector<MotionView> motions{motion(0.25, 0)};
    std::vector<RestView> rests{rest(0.0, 0)};

    client::extrapolateViews(motions, rests, 500);

    CHECK(motions[0].progress == 0.25);
    REQUIRE(rests.size() == 1);
    CHECK(rests[0].remaining == 0.0);
}

TEST_CASE("RemoteStateSource moves pieces between server messages") {
    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);

    queue.push(stateJson("false", "0.1"));
    source.advance(100);
    // The time before a message arrived is not added to it.
    CHECK(source.activeMotions()[0].progress == doctest::Approx(0.1));

    source.advance(100);
    CHECK(source.activeMotions()[0].progress == doctest::Approx(0.15));
    CHECK(source.activeRests()[0].remaining == doctest::Approx(0.9));

    // A new server state replaces the local values.
    queue.push(stateJson("false", "0.12"));
    source.advance(100);
    CHECK(source.activeMotions()[0].progress == doctest::Approx(0.12));
    CHECK(source.activeRests()[0].remaining == doctest::Approx(1.0));
}

TEST_CASE("RemoteStateSource freezes a finished game") {
    client::InboundMessageQueue queue;
    client::RemoteStateSource source(queue);

    queue.push(stateJson("true", "0.4"));
    source.advance(0);
    source.advance(100);

    CHECK(source.activeMotions()[0].progress == doctest::Approx(0.4));
    CHECK(source.activeRests()[0].remaining == doctest::Approx(1.0));
}
