#ifndef VIEW_EXTRAPOLATOR_H
#define VIEW_EXTRAPOLATOR_H

#include "realtime/MotionView.h"
#include "realtime/RestView.h"

#include <vector>

namespace client {

// Moves cached motions and rests forward between two server messages. It never
// decides arrivals or captures: the next server state replaces these values.
// Entries with an unknown duration (0) are left as they are.
void extrapolateViews(std::vector<MotionView>& motions,
                      std::vector<RestView>& rests, int dtMs);

}  // namespace client

#endif
