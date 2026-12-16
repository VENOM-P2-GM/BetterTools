#include "modules/hud/betterf3_animation.hpp"

#include <cassert>
#include <cmath>
#include <limits>

namespace {
bool near(float actual, float expected) {
    return std::abs(actual - expected) < 0.0001f;
}
}

int main() {
    betterf3::animation::SlideAnimator animator;
    assert(!animator.visible());
    assert(near(animator.progress(), 0.0f));

    // Opening progresses smoothly from hidden to fully visible.
    assert(near(animator.update(true, 0.1f), 0.875f));
    assert(near(animator.progress(), 0.5f));
    assert(animator.visible());
    assert(near(animator.update(true, 0.1f), 1.0f));
    assert(near(animator.progress(), 1.0f));

    // Closing reverses the same transition instead of clearing it immediately.
    assert(near(animator.update(false, 0.1f), 0.875f));
    assert(animator.visible());
    assert(near(animator.update(false, 0.1f), 0.0f));
    assert(!animator.visible());

    // A direction change mid-transition reverses from the current position.
    animator.reset();
    animator.update(true, 0.05f);
    const float partialProgress = animator.progress();
    animator.update(false, 0.02f);
    assert(animator.progress() < partialProgress);
    animator.update(true, 0.02f);
    assert(near(animator.progress(), partialProgress));

    // Time and speed are bounded so a long frame cannot cause an unstable jump.
    animator.reset();
    animator.update(true, 0.5f);
    assert(near(animator.progress(), 0.5f));
    animator.reset();
    animator.update(true, std::numeric_limits<float>::quiet_NaN());
    assert(near(animator.progress(), 0.0f));
    animator.update(true, 0.1f, 100.0f);
    assert(near(animator.progress(), 1.0f));
}
