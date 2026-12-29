#ifndef TRAFFIC_STATS_H
#define TRAFFIC_STATS_H

#include <atomic>
#include <cstdint>
#include <string>

struct TrafficCounter {
    std::uint64_t messages = 0;
    std::uint64_t bytes = 0;
};

struct TrafficSnapshot {
    TrafficCounter clientOut;
    TrafficCounter clientOutTick;  // subset of clientOut, not added on top of it
    TrafficCounter clientIn;
    TrafficCounter redisOut;
};

// Cumulative message/byte counters. Bytes are payload only (no frame headers).
// Safe to record from several threads; a snapshot taken while recording is in
// progress may be off by the messages still being counted.
class TrafficStats {
    struct AtomicCounter {
        std::atomic<std::uint64_t> messages{0};
        std::atomic<std::uint64_t> bytes{0};
    };

    AtomicCounter clientOut_;
    AtomicCounter clientOutTick_;
    AtomicCounter clientIn_;
    AtomicCounter redisOut_;

    static void add(AtomicCounter& counter, const std::string& payload);
    static TrafficCounter read(const AtomicCounter& counter);

public:
    // True for a state message produced by the server tick ("reason":"tick").
    static bool isTickMessage(const std::string& payload);

    void recordClientOut(const std::string& payload);
    void recordClientIn(const std::string& payload);
    void recordRedisOut(const std::string& payload);

    TrafficSnapshot snapshot() const;
};

#endif
