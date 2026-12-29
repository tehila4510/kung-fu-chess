#ifndef TICK_CLOCK_H
#define TICK_CLOCK_H

#include <chrono>
#include <optional>

// Measures how much time really passed between server ticks, so that game time
// follows the wall clock even when the tick timer fires late. The caller passes
// the current time, which keeps the class testable without waiting.
class TickClock {
public:
    using TimePoint = std::chrono::steady_clock::time_point;

    // Whole milliseconds since the previous call; 0 on the first call. The
    // sub-millisecond remainder is kept for the next call.
    int elapsedMs(TimePoint now);

private:
    std::optional<TimePoint> last_;
};

#endif
