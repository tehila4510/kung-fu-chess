#ifndef REDIS_MATCHMAKING_QUEUE_H
#define REDIS_MATCHMAKING_QUEUE_H

#include "server/redis/IMatchmakingQueue.h"
#include "server/redis/RedisClient.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Redis Sorted Set matchmaking: mm:by_elo + mm:meta:{userId}.
class RedisMatchmakingQueue : public IMatchmakingQueue {
    RedisClient& redis_;

    static std::string eloKey();
    static std::string metaKey(UserId id);
    static std::string encodeMeta(int rating, std::int64_t queuedAtMs);
    static bool parseMeta(const std::string& meta, int& rating,
                          std::int64_t& queuedAtMs);
    static std::string memberOf(UserId id);
    static UserId parseMember(const std::string& member);

public:
    static int eloWindow();
    static int queueTimeoutMs();

    explicit RedisMatchmakingQueue(RedisClient& redis);
    ~RedisMatchmakingQueue() override = default;

    RedisMatchmakingQueue(const RedisMatchmakingQueue&) = delete;
    RedisMatchmakingQueue& operator=(const RedisMatchmakingQueue&) = delete;

    bool enqueue(UserId id, int rating, TimePoint queuedAt) override;
    void remove(UserId id) override;
    std::optional<MatchPair> tryMatch(UserId joiner) override;
    std::vector<UserId> expire(TimePoint now) override;

    bool contains(UserId id) const override;
    std::size_t size() const override;
};

#endif
