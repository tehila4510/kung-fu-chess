#ifndef IN_MEMORY_MATCHMAKING_QUEUE_H
#define IN_MEMORY_MATCHMAKING_QUEUE_H

#include "server/redis/IMatchmakingQueue.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

// In-memory IMatchmakingQueue for CI. Mirrors MatchQueue ELO/FIFO/timeout rules
class InMemoryMatchmakingQueue : public IMatchmakingQueue {
public:
    static int eloWindow();
    static int queueTimeoutMs();

    InMemoryMatchmakingQueue() = default;
    ~InMemoryMatchmakingQueue() override = default;

    InMemoryMatchmakingQueue(const InMemoryMatchmakingQueue&) = delete;
    InMemoryMatchmakingQueue& operator=(const InMemoryMatchmakingQueue&) = delete;

    bool enqueue(UserId id, int rating, TimePoint queuedAt) override;
    void remove(UserId id) override;
    std::optional<MatchPair> tryMatch(UserId joiner) override;
    std::vector<UserId> expire(TimePoint now) override;

    bool contains(UserId id) const override;
    std::size_t size() const override;
    std::size_t bucketCount() const;
    std::size_t bucketSize(int rating) const;

private:
    struct Waiter {
        int rating = 0;
        TimePoint queuedAt{};
        std::list<UserId>::iterator bucketIt{};
    };

    std::unordered_map<UserId, Waiter> entries_;
    std::map<int, std::list<UserId>> buckets_;
};

#endif
