#include "server/redis/InMemoryMatchmakingQueue.h"

#include "util/Env.h"

#include <cmath>

int InMemoryMatchmakingQueue::eloWindow() {
    return envOrInt("ELO_WINDOW", kDefaultEloWindow);
}

int InMemoryMatchmakingQueue::queueTimeoutMs() {
    return envOrInt("MATCH_QUEUE_TIMEOUT_MS", kDefaultQueueTimeoutMs);
}

bool InMemoryMatchmakingQueue::enqueue(UserId id, int rating,
                                       TimePoint queuedAt) {
    if (entries_.find(id) != entries_.end()) {
        return false;
    }
    auto& bucket = buckets_[rating];
    bucket.push_back(id);
    Waiter waiter;
    waiter.rating = rating;
    waiter.queuedAt = queuedAt;
    waiter.bucketIt = std::prev(bucket.end());
    entries_.emplace(id, waiter);
    return true;
}

void InMemoryMatchmakingQueue::remove(UserId id) {
    auto entryIt = entries_.find(id);
    if (entryIt == entries_.end()) {
        return;
    }
    const int rating = entryIt->second.rating;
    auto bucketIt = buckets_.find(rating);
    if (bucketIt != buckets_.end()) {
        bucketIt->second.erase(entryIt->second.bucketIt);
        if (bucketIt->second.empty()) {
            buckets_.erase(bucketIt);
        }
    }
    entries_.erase(entryIt);
}

std::optional<IMatchmakingQueue::MatchPair> InMemoryMatchmakingQueue::tryMatch(
    UserId joiner) {
    auto joinerIt = entries_.find(joiner);
    if (joinerIt == entries_.end()) {
        return std::nullopt;
    }

    const int rating = joinerIt->second.rating;
    const int window = eloWindow();
    const int low = rating - window;
    const int high = rating + window;

    auto begin = buckets_.lower_bound(low);
    auto end = buckets_.upper_bound(high);

    UserId best = 0;
    bool found = false;
    TimePoint bestTime{};

    for (auto bucketIt = begin; bucketIt != end; ++bucketIt) {
        for (UserId candidate : bucketIt->second) {
            if (candidate == joiner) {
                continue;
            }
            auto candIt = entries_.find(candidate);
            if (candIt == entries_.end()) {
                continue;
            }
            if (std::abs(candIt->second.rating - rating) > window) {
                continue;
            }
            if (!found || candIt->second.queuedAt < bestTime) {
                best = candidate;
                bestTime = candIt->second.queuedAt;
                found = true;
            }
        }
    }

    if (!found) {
        return std::nullopt;
    }

    remove(best);
    remove(joiner);
    return MatchPair{best, joiner};
}

std::vector<IMatchmakingQueue::UserId> InMemoryMatchmakingQueue::expire(
    TimePoint now) {
    std::vector<UserId> expired;
    for (const auto& entry : entries_) {
        const auto ageMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(
                now - entry.second.queuedAt)
                .count();
        if (ageMs >= queueTimeoutMs()) {
            expired.push_back(entry.first);
        }
    }
    for (UserId id : expired) {
        remove(id);
    }
    return expired;
}

bool InMemoryMatchmakingQueue::contains(UserId id) const {
    return entries_.find(id) != entries_.end();
}

std::size_t InMemoryMatchmakingQueue::size() const {
    return entries_.size();
}

std::size_t InMemoryMatchmakingQueue::bucketCount() const {
    return buckets_.size();
}

std::size_t InMemoryMatchmakingQueue::bucketSize(int rating) const {
    auto it = buckets_.find(rating);
    if (it == buckets_.end()) {
        return 0;
    }
    return it->second.size();
}
