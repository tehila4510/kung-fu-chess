#include "doctest.h"

#include "auth/AuthResult.h"
#include "auth/Elo.h"
#include "auth/PostgresUserRepository.h"
#include "auth/UserService.h"

#include <cstdlib>
#include <string>

namespace {

const char* pgTestUrl() {
    const char* url = std::getenv("KFC_PG_TEST_URL");
    if (url != nullptr && url[0] != '\0') {
        return url;
    }
    return nullptr;
}

}  // namespace

TEST_CASE("PostgresUserRepository register login elo (gated)") {
    const char* url = pgTestUrl();
    if (url == nullptr) {
        MESSAGE("skipped: set KFC_PG_TEST_URL to run Postgres integration test");
        return;
    }

    PostgresUserRepository repo(url);
    UserService users(repo);

    const std::string white = "pg_it_white";
    const std::string black = "pg_it_black";

    // Unique-ish suffix so re-runs against a shared DB do not collide on INSERT.
    // Prefer clean DB for CI; overwrite rating path still works after first run.
    const AuthResult createdW = users.loginOrRegister(white, "pw");
    const AuthResult createdB = users.loginOrRegister(black, "pw");
    REQUIRE(createdW.ok);
    REQUIRE(createdB.ok);

    const AuthResult login = users.loginOrRegister(white, "pw");
    CHECK(login.ok);
    CHECK(login.reason == "ok");
    CHECK(login.userId > 0);
    CHECK(login.userId == createdW.userId);
    CHECK(createdB.userId > 0);
    CHECK(createdB.userId != createdW.userId);

    const int wBefore = repo.getRating(white);
    const int bBefore = repo.getRating(black);
    users.applyGameResult(white, black, 'W');
    CHECK(repo.getRating(white) == elo::updateRating(wBefore, bBefore, 1.0));
    CHECK(repo.getRating(black) == elo::updateRating(bBefore, wBefore, 0.0));
}
