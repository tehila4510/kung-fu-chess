#include "server/TickClock.h"

int TickClock::elapsedMs(TimePoint now) {
    if (!last_) {
        last_ = now;
        return 0;
    }
    const auto elapsed =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - *last_);
    // Advance by the reported amount only, not to `now`.
    *last_ += elapsed;
    return static_cast<int>(elapsed.count());
}
