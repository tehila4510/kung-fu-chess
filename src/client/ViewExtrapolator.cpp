#include "client/ViewExtrapolator.h"

#include <algorithm>

namespace client {
namespace {

// Absorbs floating point error, so a rest that used its whole time is removed.
constexpr double kRestDoneEpsilon = 1e-9;

double fractionOf(int dtMs, int durationMs) {
    return static_cast<double>(dtMs) / static_cast<double>(durationMs);
}

}  // namespace

void extrapolateViews(std::vector<MotionView>& motions,
                      std::vector<RestView>& rests, int dtMs) {
    if (dtMs <= 0) {
        return;
    }

    // A finished motion stays at its destination until the server confirms it.
    for (MotionView& motion : motions) {
        if (motion.durationMs > 0) {
            motion.progress = std::min(
                motion.progress + fractionOf(dtMs, motion.durationMs), 1.0);
        }
    }

    for (RestView& rest : rests) {
        if (rest.durationMs > 0) {
            rest.remaining -= fractionOf(dtMs, rest.durationMs);
        }
    }
    rests.erase(std::remove_if(rests.begin(), rests.end(),
                               [](const RestView& rest) {
                                   return rest.durationMs > 0 &&
                                          rest.remaining <= kRestDoneEpsilon;
                               }),
                rests.end());
}

}  // namespace client
