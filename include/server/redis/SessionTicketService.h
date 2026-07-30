#ifndef SESSION_TICKET_SERVICE_H
#define SESSION_TICKET_SERVICE_H

#include "server/redis/ISessionTicketStore.h"

#include <cstdint>
#include <string>

enum class SessionTicketStatus {
    Ok,
    Invalid,
    Expired,
    Replay,
    Mismatch
};

// Issues and validates HMAC session tickets bound to (userId, roomId).
class SessionTicketService {
    std::string secret_;
    ISessionTicketStore& store_;

public:
    static constexpr int kDefaultTicketTtlSeconds = 30;
    static constexpr int kDefaultUsedTtlSeconds = 60;

    static int ticketTtlSeconds();
    static int usedTtlSeconds();
    // Throws std::invalid_argument if SESSION_TICKET_SECRET is unset/empty.
    static std::string requireSecretFromEnv();

    SessionTicketService(std::string secret, ISessionTicketStore& store);
    ~SessionTicketService() = default;

    SessionTicketService(const SessionTicketService&) = delete;
    SessionTicketService& operator=(const SessionTicketService&) = delete;

    // Wire form: userId.roomId.expUnix.nonce.hmacHex
    std::string issue(std::int64_t userId, const std::string& roomId);
    SessionTicketStatus validate(const std::string& ticket, std::int64_t userId,
                                 const std::string& roomId);
};

const char* toString(SessionTicketStatus status);

#endif
