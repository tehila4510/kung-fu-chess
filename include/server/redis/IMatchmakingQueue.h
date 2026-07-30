#ifndef I_MATCHMAKING_QUEUE_H
#define I_MATCHMAKING_QUEUE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

class IMatchmakingQueue {
public:
    using UserId = std::int64_t;
    using TimePoint = std::chrono::steady_clock::time_point;

    static constexpr int kDefaultEloWindow = 100;
    static constexpr int kDefaultQueueTimeoutMs = 60000;

    struct MatchPair {
        UserId white = 0;  // earlier queuedAt
        UserId black = 0;  // joiner (or later waiter)
    };

    virtual ~IMatchmakingQueue() = default;

    virtual bool enqueue(UserId id, int rating, TimePoint queuedAt) = 0;
    virtual void remove(UserId id) = 0;
    virtual std::optional<MatchPair> tryMatch(UserId joiner) = 0;
    virtual std::vector<UserId> expire(TimePoint now) = 0;

    virtual bool contains(UserId id) const = 0;
    virtual std::size_t size() const = 0;
};

#endif
