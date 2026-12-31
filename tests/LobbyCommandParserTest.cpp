#include "doctest.h"
#include "protocol/LobbyCommandParser.h"

#include <string>

using protocol::LobbyCommandKind;
using protocol::parseLobbyCommand;

TEST_CASE("parseLobbyCommand: PLAY and LEAVE_ROOM must match exactly") {
    CHECK(parseLobbyCommand("PLAY").kind == LobbyCommandKind::Play);
    CHECK(parseLobbyCommand("LEAVE_ROOM").kind == LobbyCommandKind::LeaveRoom);

    for (const std::string line :
         {"PLAY ", "PLAYx", "play", " PLAY", "LEAVE_ROOM ", "LEAVE_ROOMx"}) {
        CAPTURE(line);
        CHECK(parseLobbyCommand(line).kind == LobbyCommandKind::Other);
    }
}

TEST_CASE("parseLobbyCommand: CREATE_ROOM") {
    SUBCASE("with and without a code") {
        for (const std::string line : {"CREATE_ROOM", "CREATE_ROOM "}) {
            CAPTURE(line);
            const auto command = parseLobbyCommand(line);
            CHECK(command.kind == LobbyCommandKind::CreateRoom);
            CHECK(command.wellFormed);
            CHECK(command.code.empty());
        }
        CHECK(parseLobbyCommand("CREATE_ROOM abc").code == "abc");
    }
    SUBCASE("the code is passed on untouched") {
        CHECK(parseLobbyCommand("CREATE_ROOM  a b ").code == " a b ");
    }
    SUBCASE("glued text is malformed") {
        for (const std::string line : {"CREATE_ROOMx", "CREATE_ROOM_"}) {
            CAPTURE(line);
            const auto command = parseLobbyCommand(line);
            CHECK(command.kind == LobbyCommandKind::CreateRoom);
            CHECK_FALSE(command.wellFormed);
        }
    }
}

TEST_CASE("parseLobbyCommand: JOIN_ROOM") {
    const auto joined = parseLobbyCommand("JOIN_ROOM abc");
    CHECK(joined.kind == LobbyCommandKind::JoinRoom);
    CHECK(joined.wellFormed);
    CHECK(joined.code == "abc");

    for (const std::string line : {"JOIN_ROOM", "JOIN_ROOM ", "JOIN_ROOMabc"}) {
        CAPTURE(line);
        const auto command = parseLobbyCommand(line);
        CHECK(command.kind == LobbyCommandKind::JoinRoom);
        CHECK_FALSE(command.wellFormed);
    }
}

TEST_CASE("parseLobbyCommand: everything else is Other") {
    for (const std::string line :
         {"", "WMe2e4", "BIND_ROOM 1 t", "CREATE", "JOIN"}) {
        CAPTURE(line);
        CHECK(parseLobbyCommand(line).kind == LobbyCommandKind::Other);
    }
}
