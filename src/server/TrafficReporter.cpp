#include "server/TrafficReporter.h"

#include "util/Env.h"

#include <sstream>

namespace {

void appendCounter(std::ostringstream& out, const char* name,
                   const TrafficCounter& counter) {
    out << name << '=' << counter.messages << " msgs/" << counter.bytes
        << " B";
}

}  // namespace

int TrafficReporter::configuredIntervalMs() {
    return envOrInt("TRAFFIC_LOG_INTERVAL_MS", kDefaultIntervalMs);
}

std::string TrafficReporter::format(const TrafficSnapshot& snapshot) {
    std::ostringstream out;
    out << "totals: ";
    appendCounter(out, "client_out", snapshot.clientOut);
    out << " (";
    appendCounter(out, "tick", snapshot.clientOutTick);
    out << "), ";
    appendCounter(out, "client_in", snapshot.clientIn);
    out << ", ";
    appendCounter(out, "redis_out", snapshot.redisOut);
    return out.str();
}

TrafficReporter::TrafficReporter(const TrafficStats& stats,
                                 const Logger& logger, int intervalMs,
                                 TimePoint start)
    : stats_(stats), logger_(logger), intervalMs_(intervalMs), last_(start) {}

bool TrafficReporter::maybeReport(TimePoint now) {
    if (intervalMs_ <= 0 ||
        now - last_ < std::chrono::milliseconds(intervalMs_)) {
        return false;
    }
    last_ = now;

    const TrafficSnapshot snapshot = stats_.snapshot();
    // Tick messages are part of clientOut, so they are not added again.
    const std::uint64_t messages = snapshot.clientOut.messages +
                                   snapshot.clientIn.messages +
                                   snapshot.redisOut.messages;
    if (messages == lastMessages_) {
        return false;
    }
    lastMessages_ = messages;
    ++reportCount_;
    logger_.log(LogLevel::Info, "Traffic", format(snapshot));
    return true;
}

std::size_t TrafficReporter::reportCount() const {
    return reportCount_;
}
