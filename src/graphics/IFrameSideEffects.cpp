#include "graphics/IFrameSideEffects.h"

namespace graphics {

GameSnapshot NoOpFrameSideEffects::captureBeforeAdvance() {
    return GameSnapshot{};
}

void NoOpFrameSideEffects::onAfterAdvance(const GameSnapshot&) {}

long long NoOpFrameSideEffects::elapsedMs() const {
    return 0;
}

}  // namespace graphics
