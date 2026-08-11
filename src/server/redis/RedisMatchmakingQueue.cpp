#include "server/redis/RedisMatchmakingQueue.h"

#include "util/Env.h"

#include <cmath>
#include <cstdlib>

std::string RedisMatchmakingQueue::eloKey() {
    return "mm:by_elo";
}

std::string RedisMatchmakingQueue::metaKey(UserId id) {
    return "mm:meta:" + std::to_string(id);
}

std::string RedisMatchmakingQueue::encodeMeta(int rating,
                                              std::int64_t queuedAtMs) {
    return std::to_string(rating) + "|" + std::to_string(queuedAtMs);
}

bool RedisMatchmakingQueue::parseMeta(const std::string& meta, int& rating,
                                      std::int64_t& queuedAtMs) {
    const auto bar = meta.find('|');
    if (bar == std::string::npos) {
        return false;
    }
    rating = std::atoi(meta.substr(0, bar).c_str());
    queuedAtMs = std::strtoll(meta.substr(bar + 1).c_str(), nullptr, 10);
    return true;
}

std::string RedisMatchmakingQueue::memberOf(UserId id) {
    return std::to_string(id);
}

IMatchmakingQueue::UserId RedisMatchmakingQueue::parseMember(
    const std::string& member) {
    return static_cast<UserId>(std::strtoll(member.c_str(), nullptr, 10));
}

int RedisMatchmakingQueue::eloWindow() {
    return envOrInt("ELO_WINDOW", kDefaultEloWindow);
}

int RedisMatchmakingQueue::queueTimeoutMs() {
    return envOrInt("MATCH_QUEUE_TIMEOUT_MS", kDefaultQueueTimeoutMs);
}

RedisMatchmakingQueue::RedisMatchmakingQueue(RedisClient& redis)
    : redis_(redis) {}

bool RedisMatchmakingQueue::enqueue(UserId id, int rating, TimePoint queuedAt) {
    if (id <= 0 || contains(id)) {
        return false;
    }
    const std::int64_t queuedAtMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            queuedAt.time_since_epoch())
            .count();
    redis_.set(metaKey(id), encodeMeta(rating, queuedAtMs));
    redis_.zadd(eloKey(), static_cast<double>(rating), memberOf(id));
    return true;
}

void RedisMatchmakingQueue::remove(UserId id) {
    if (id <= 0) {
        return;
    }
    redis_.zrem(eloKey(), memberOf(id));
    redis_.del(metaKey(id));
}

std::optional<IMatchmakingQueue::MatchPair> RedisMatchmakingQueue::tryMatch(
    UserId joiner) {
    const auto joinerMeta = redis_.get(metaKey(joiner));
    if (!joinerMeta) {
        return std::nullopt;
    }
    int rating = 0;
    std::int64_t joinerQueuedAt = 0;
    if (!parseMeta(*joinerMeta, rating, joinerQueuedAt)) {
        remove(joiner);
        return std::nullopt;
    }

    const int window = eloWindow();
    const double low = static_cast<double>(rating - window);
    const double high = static_cast<double>(rating + window);
    const auto candidates = redis_.zrangeByScore(eloKey(), low, high);

    UserId best = 0;
    bool found = false;
    std::int64_t bestTime = 0;

    for (const std::string& member : candidates) {
        const UserId candidate = parseMember(member);
        if (candidate == joiner || candidate <= 0) {
            continue;
        }
        const auto meta = redis_.get(metaKey(candidate));
        if (!meta) {
            continue;
        }
        int candRating = 0;
        std::int64_t candQueuedAt = 0;
        if (!parseMeta(*meta, candRating, candQueuedAt)) {
            continue;
        }
        if (std::abs(candRating - rating) > window) {
            continue;
        }
        if (!found || candQueuedAt < bestTime) {
            best = candidate;
            bestTime = candQueuedAt;
            found = true;
        }
    }

    if (!found) {
        return std::nullopt;
    }

    remove(best);
    remove(joiner);
    return MatchPair{best, joiner};
}

std::vector<IMatchmakingQueue::UserId> RedisMatchmakingQueue::expire(
    TimePoint now) {
    const std::int64_t nowMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(
            now.time_since_epoch())
            .count();
    const int timeout = queueTimeoutMs();
    std::vector<UserId> expired;
    for (const std::string& member : redis_.zrangeAll(eloKey())) {
        const UserId id = parseMember(member);
        if (id <= 0) {
            continue;
        }
        const auto meta = redis_.get(metaKey(id));
        if (!meta) {
            redis_.zrem(eloKey(), member);
            continue;
        }
        int rating = 0;
        std::int64_t queuedAtMs = 0;
        if (!parseMeta(*meta, rating, queuedAtMs)) {
            remove(id);
            continue;
        }
        if (nowMs - queuedAtMs >= timeout) {
            expired.push_back(id);
        }
    }
    for (UserId id : expired) {
        remove(id);
    }
    return expired;
}

bool RedisMatchmakingQueue::contains(UserId id) const {
    if (id <= 0) {
        return false;
    }
    return redis_.zscore(eloKey(), memberOf(id)).has_value();
}

std::size_t RedisMatchmakingQueue::size() const {
    return redis_.zcard(eloKey());
}
