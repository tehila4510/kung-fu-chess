#ifndef IFRAME_SIDE_EFFECTS_H
#define IFRAME_SIDE_EFFECTS_H

#include "model/GameSnapshot.h"

namespace graphics {

// Side-effect hook for frame advance. Online uses NoOp.
class IFrameSideEffects {
public:
    virtual ~IFrameSideEffects() = default;

    virtual GameSnapshot captureBeforeAdvance() = 0;
    virtual void onAfterAdvance(const GameSnapshot& before) = 0;
    virtual long long elapsedMs() const = 0;
};

class NoOpFrameSideEffects : public IFrameSideEffects {
public:
    GameSnapshot captureBeforeAdvance() override;
    void onAfterAdvance(const GameSnapshot& before) override;
    long long elapsedMs() const override;
};

}  // namespace graphics

#endif
