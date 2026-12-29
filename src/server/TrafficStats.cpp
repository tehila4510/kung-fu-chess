#include "server/TrafficStats.h"

void TrafficStats::add(AtomicCounter& counter, const std::string& payload) {
    counter.messages.fetch_add(1, std::memory_order_relaxed);
    counter.bytes.fetch_add(payload.size(), std::memory_order_relaxed);
}

TrafficCounter TrafficStats::read(const AtomicCounter& counter) {
    TrafficCounter out;
    out.messages = counter.messages.load(std::memory_order_relaxed);
    out.bytes = counter.bytes.load(std::memory_order_relaxed);
    return out;
}

bool TrafficStats::isTickMessage(const std::string& payload) {
    return payload.find("\"reason\":\"tick\"") != std::string::npos;
}

void TrafficStats::recordClientOut(const std::string& payload) {
    add(clientOut_, payload);
    if (isTickMessage(payload)) {
        add(clientOutTick_, payload);
    }
}

void TrafficStats::recordClientIn(const std::string& payload) {
    add(clientIn_, payload);
}

void TrafficStats::recordRedisOut(const std::string& payload) {
    add(redisOut_, payload);
}

TrafficSnapshot TrafficStats::snapshot() const {
    TrafficSnapshot out;
    out.clientOut = read(clientOut_);
    out.clientOutTick = read(clientOutTick_);
    out.clientIn = read(clientIn_);
    out.redisOut = read(redisOut_);
    return out;
}
