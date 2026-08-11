#ifndef MATCH_COORDINATOR_H
#define MATCH_COORDINATOR_H

#include "server/ConnectionRegistry.h"
#include "server/redis/IMatchmakingQueue.h"

#include <cstdint>
#include <string>
#include <vector>

struct MatchPlayResult {
    enum class Kind { Rejected, Searching, Matched } kind = Kind::Rejected;
    std::string rejectReason;
    ConnectionHdl white;
    ConnectionHdl black;
    std::int64_t whiteUserId = 0;
    std::int64_t blackUserId = 0;
};

struct MatchExpireEvent {
    ConnectionHdl hdl;
    std::int64_t userId = 0;
};

class MatchCoordinator {
    ConnectionRegistry& registry_;
    IMatchmakingQueue& queue_;

    bool isMatchable(IMatchmakingQueue::UserId userId) const;
    void reenqueueIfQueued(IMatchmakingQueue::UserId userId);

public:
    MatchCoordinator(ConnectionRegistry& registry, IMatchmakingQueue& queue);

    void removeFromQueue(IMatchmakingQueue::UserId userId);
    MatchPlayResult play(ConnectionHdl hdl);
    // Auth path: queue only (no ConnectionRegistry Queued mutation).
    MatchPlayResult playForUser(std::int64_t userId, int rating);
    std::vector<MatchExpireEvent> expire(IMatchmakingQueue::TimePoint now);
};

#endif
