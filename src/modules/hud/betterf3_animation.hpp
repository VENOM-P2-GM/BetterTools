#pragma once

#include <algorithm>
#include <cmath>

namespace betterf3::animation {

// Drives the BetterF3 slide/fade transition in either direction. Progress is
// kept linear for predictable reversal, then eased for drawing.
struct SlideAnimator {
    float update(bool targetOpen, float dtSeconds, float speed = 1.0f) noexcept {
        const float target = targetOpen ? 1.0f : 0.0f;
        const float dt = std::isfinite(dtSeconds)
            ? std::clamp(dtSeconds, 0.0f, 0.1f) : 0.0f;
        const float safeSpeed = std::isfinite(speed)
            ? std::clamp(speed, 0.2f, 3.0f) : 1.0f;
        const float step = dt * safeSpeed * 5.0f;

        if (m_progress < target) {
            m_progress = std::min(target, m_progress + step);
        } else if (m_progress > target) {
            m_progress = std::max(target, m_progress - step);
        }
        return eased();
    }

    float eased() const noexcept {
        const float t = std::clamp(m_progress, 0.0f, 1.0f);
        const float inverse = 1.0f - t;
        return 1.0f - inverse * inverse * inverse;
    }

    bool visible() const noexcept { return m_progress > 0.001f; }
    float progress() const noexcept { return m_progress; }
    void reset() noexcept { m_progress = 0.0f; }

private:
    float m_progress = 0.0f;
};

} // namespace betterf3::animation
