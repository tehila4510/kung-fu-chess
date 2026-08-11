#include "doctest.h"

#include "FakeUserRepository.h"
#include "auth/UserService.h"
#include "server/ConnectionRegistry.h"
#include "server/LocalRoomCommandRelay.h"
#include "server/RoomManager.h"
#include "server/redis/GameAllocator.h"
#include "server/redis/InMemoryRoutingStore.h"
#include "server/redis/InMemorySessionTicketStore.h"
#include "server/redis/SessionTicketService.h"

#include <memory>
#include <sstream>

namespace {

ConnectionHdl makeHdl(std::shared_ptr<void>& alive) {
    alive = std::make_shared<int>(0);
    return alive;
}

}  // namespace

TEST_CASE("LocalRoomCommandRelay rejects unknown user and room mismatch") {
    FakeUserRepository repo;
    UserService users(repo);
    ConnectionRegistry registry;
    std::ostringstream moveLog;
    std::ostringstream soundOut;
    InMemorySessionTicketStore ticketStore;
    SessionTicketService tickets("test-session-ticket-secret", ticketStore);
    InMemoryRoutingStore routing;
    GameAllocator allocator(routing);
    routing.registerContainer("test-container");
    RoomManager rooms(registry, users, tickets, routing, allocator, moveLog,
                      "assets/sounds", soundOut);
    LocalRoomCommandRelay relay(rooms, registry);

    SeatCommandRequest missingUser;
    missingUser.userId = 99;
    missingUser.roomId = "1";
    missingUser.wire = "STATE";
    CHECK(relay.sendSeatCommand(missingUser).errorReason == "not_seated");

    std::shared_ptr<void> alive;
    ConnectionHdl hdl = makeHdl(alive);
    registry.registerConnection(hdl);
    registry.setAuthenticated(hdl, "alice", 1500, 7);
    registry.setSeated(hdl, 1, 'W');
    registry.setRoomBound(hdl, "1");

    SeatCommandRequest mismatch;
    mismatch.userId = 7;
    mismatch.roomId = "999";
    mismatch.wire = "STATE";
    CHECK(relay.sendSeatCommand(mismatch).errorReason == "ticket_mismatch");
}
