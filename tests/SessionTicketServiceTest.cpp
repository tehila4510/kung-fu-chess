#include "doctest.h"

#include "server/redis/InMemorySessionTicketStore.h"
#include "server/redis/SessionTicketService.h"

namespace {

int statusInt(SessionTicketStatus s) {
    return static_cast<int>(s);
}

}  // namespace

TEST_CASE("SessionTicketService issue validate replay mismatch") {
    InMemorySessionTicketStore store;
    SessionTicketService tickets("unit-test-secret", store);

    const std::string ticket = tickets.issue(42, "7");
    CHECK(statusInt(tickets.validate(ticket, 42, "7")) ==
          statusInt(SessionTicketStatus::Ok));
    CHECK(statusInt(tickets.validate(ticket, 42, "7")) ==
          statusInt(SessionTicketStatus::Replay));
}

TEST_CASE("SessionTicketService mismatch and tamper") {
    InMemorySessionTicketStore store;
    SessionTicketService tickets("unit-test-secret", store);
    const std::string ticket = tickets.issue(42, "7");

    CHECK(statusInt(tickets.validate(ticket, 99, "7")) ==
          statusInt(SessionTicketStatus::Mismatch));
    CHECK(statusInt(tickets.validate(ticket, 42, "8")) ==
          statusInt(SessionTicketStatus::Mismatch));

    std::string tampered = ticket;
    tampered.back() = tampered.back() == '0' ? '1' : '0';
    CHECK(statusInt(tickets.validate(tampered, 42, "7")) ==
          statusInt(SessionTicketStatus::Invalid));
}

TEST_CASE("toString maps ticket status codes") {
    CHECK(std::string(toString(SessionTicketStatus::Ok)) == "ok");
    CHECK(std::string(toString(SessionTicketStatus::Expired)) == "ticket_expired");
    CHECK(std::string(toString(SessionTicketStatus::Replay)) == "ticket_replay");
}
