#ifndef REDIS_SESSION_TICKET_STORE_H
#define REDIS_SESSION_TICKET_STORE_H

#include "server/redis/ISessionTicketStore.h"
#include "server/redis/RedisClient.h"

#include <string>

// Consume-once ticket nonces via SET NX EX (ticket:used:{nonce}).
class RedisSessionTicketStore : public ISessionTicketStore {
    RedisClient& redis_;

public:
    explicit RedisSessionTicketStore(RedisClient& redis);
    ~RedisSessionTicketStore() override = default;

    RedisSessionTicketStore(const RedisSessionTicketStore&) = delete;
    RedisSessionTicketStore& operator=(const RedisSessionTicketStore&) = delete;

    bool tryMarkUsed(const std::string& nonce, int ttlSeconds) override;
};

#endif
