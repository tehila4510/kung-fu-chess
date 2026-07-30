#ifndef I_SESSION_TICKET_STORE_H
#define I_SESSION_TICKET_STORE_H

#include <string>

// Consume-once ticket nonce store (Redis NX+EX in prod).
class ISessionTicketStore {
public:
    virtual ~ISessionTicketStore() = default;
    
    virtual bool tryMarkUsed(const std::string& nonce, int ttlSeconds) = 0;
};

#endif
