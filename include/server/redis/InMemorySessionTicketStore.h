#ifndef IN_MEMORY_SESSION_TICKET_STORE_H
#define IN_MEMORY_SESSION_TICKET_STORE_H

#include "server/redis/ISessionTicketStore.h"

#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>

class InMemorySessionTicketStore : public ISessionTicketStore {
    using Clock = std::chrono::steady_clock;

    mutable std::mutex mutex_;
    std::unordered_map<std::string, Clock::time_point> usedUntil_;

    void purgeExpired(Clock::time_point now);

public:
    InMemorySessionTicketStore() = default;
    ~InMemorySessionTicketStore() override = default;

    InMemorySessionTicketStore(const InMemorySessionTicketStore&) = delete;
    InMemorySessionTicketStore& operator=(const InMemorySessionTicketStore&) =
        delete;

    bool tryMarkUsed(const std::string& nonce, int ttlSeconds) override;
};

#endif
