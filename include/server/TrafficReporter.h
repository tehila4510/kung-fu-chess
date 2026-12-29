#ifndef TRAFFIC_REPORTER_H
#define TRAFFIC_REPORTER_H

#include "server/TrafficStats.h"
#include "util/Logger.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>

// Writes the cumulative traffic counters to the log at a fixed interval.
// Intervals without new traffic are skipped, so an idle server stays quiet.
class TrafficReporter {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    static constexpr int kDefaultIntervalMs = 10000;

    // TRAFFIC_LOG_INTERVAL_MS; zero or negative disables the report.
    static int configuredIntervalMs();
    static std::string format(const TrafficSnapshot& snapshot);

    TrafficReporter(const TrafficStats& stats, const Logger& logger,
                    int intervalMs, TimePoint start);

    // Returns true when a line was written.
    bool maybeReport(TimePoint now);
    std::size_t reportCount() const;

private:
    const TrafficStats& stats_;
    const Logger& logger_;
    int intervalMs_;
    TimePoint last_;
    std::uint64_t lastMessages_ = 0;
    std::size_t reportCount_ = 0;
};

#endif
