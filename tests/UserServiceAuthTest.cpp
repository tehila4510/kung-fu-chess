#include "doctest.h"

#include "auth/AuthResult.h"
#include "auth/Elo.h"
#include "auth/SqliteUserRepository.h"
#include "auth/UserService.h"

#include <filesystem>
#include <string>

namespace {

std::string tempDbPath(const std::string& name) {
    const auto dir = std::filesystem::temp_directory_path() / "kfc_auth_tests";
    std::filesystem::create_directories(dir);
    return (dir / name).string();
}

}  // namespace

TEST_CASE("UserService login / register / bad password") {
    SqliteUserRepository repo(":memory:");
    UserService users(repo);

    SUBCASE("new username registers at rating 1200") {
        const AuthResult created = users.loginOrRegister("newbie", "secret");
        CHECK(created.ok);
        CHECK(created.reason == "registered");
        CHECK(created.rating == elo::configuredInitialRating());
        CHECK(created.rating == 1200);
    }

    SUBCASE("wrong password is bad_password and grants no session") {
        REQUIRE(users.loginOrRegister("alice", "right").ok);
        const AuthResult bad = users.loginOrRegister("alice", "wrong");
        CHECK_FALSE(bad.ok);
        CHECK(bad.reason == "bad_password");
        CHECK(bad.rating == 0);
    }

    SUBCASE("correct password returns stored rating") {
        REQUIRE(users.loginOrRegister("bob", "pw").ok);
        const AuthResult ok = users.loginOrRegister("bob", "pw");
        CHECK(ok.ok);
        CHECK(ok.reason == "ok");
        CHECK(ok.rating == 1200);
    }
}

TEST_CASE("UserService ELO update follows formula") {
    SqliteUserRepository repo(":memory:");
    UserService users(repo);
    REQUIRE(users.loginOrRegister("white", "x").ok);
    REQUIRE(users.loginOrRegister("black", "x").ok);

    const int wBefore = repo.getRating("white");
    const int bBefore = repo.getRating("black");
    const int expectedW = elo::updateRating(wBefore, bBefore, 1.0);
    const int expectedB = elo::updateRating(bBefore, wBefore, 0.0);

    users.applyGameResult("white", "black", 'W');

    CHECK(repo.getRating("white") == expectedW);
    CHECK(repo.getRating("black") == expectedB);
    CHECK(expectedW > wBefore);
    CHECK(expectedB < bBefore);
}

TEST_CASE("SqliteUserRepository rating survives reopen (SQLite persistence)") {
    const std::string path = tempDbPath("persist_rating.db");
    std::filesystem::remove(path);

    int whiteAfter = 0;
    int blackAfter = 0;
    {
        SqliteUserRepository repo(path);
        UserService users(repo);
        REQUIRE(users.loginOrRegister("white", "pw").ok);
        REQUIRE(users.loginOrRegister("black", "pw").ok);
        users.applyGameResult("white", "black", 'W');
        whiteAfter = repo.getRating("white");
        blackAfter = repo.getRating("black");
        CHECK(whiteAfter != 1200);
        CHECK(blackAfter != 1200);
    }

    {
        SqliteUserRepository reopened(path);
        CHECK(reopened.getRating("white") == whiteAfter);
        CHECK(reopened.getRating("black") == blackAfter);
        CHECK(reopened.getRating("white") != 1200);
    }

    std::error_code ec;
    std::filesystem::remove(path, ec);
}
