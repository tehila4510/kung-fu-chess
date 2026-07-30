#include "server/redis/InMemorySessionTicketStore.h"

void InMemorySessionTicketStore::purgeExpired(Clock::time_point now) {
    for (auto it = usedUntil_.begin(); it != usedUntil_.end();) {
        if (it->second <= now) {
            it = usedUntil_.erase(it);
        } else {
            ++it;
        }
    }
}

bool InMemorySessionTicketStore::tryMarkUsed(const std::string& nonce,
                                             int ttlSeconds) {
    if (nonce.empty() || ttlSeconds <= 0) {
        return false;
    }

    const auto now = Clock::now();
    std::lock_guard<std::mutex> lock(mutex_);
    purgeExpired(now);

    const auto it = usedUntil_.find(nonce);
    if (it != usedUntil_.end() && it->second > now) {
        return false;
    }

    usedUntil_[nonce] = now + std::chrono::seconds(ttlSeconds);
    return true;
}
