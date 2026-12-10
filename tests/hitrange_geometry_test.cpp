#include "modules/visual/HitRangeGeometry.hpp"
#include <cassert>
#include <cmath>

using namespace bettertools::hitrange;

int main() {
    // Segment count keeps spacing near 0.25 blocks and stays in bounds.
    assert(circleSegments(0.0f) == 32);
    assert(circleSegments(0.5f) == 32);
    assert(circleSegments(3.0f) == 75); // 2*pi*3 / 0.25 = 75.4 -> 75
    assert(circleSegments(100.0f) == 128);

    const Vec3 center{4.0f, 2.0f, -3.0f};
    const float radius = 3.0f;
    for (int i = 0; i < circleSegments(radius); ++i) {
        const float angle = 6.2831853f * static_cast<float>(i) / static_cast<float>(circleSegments(radius));
        const auto point = circlePoint(center, radius, angle);
        assert(point.y == center.y);
        const float dx = point.x - center.x;
        const float dz = point.z - center.z;
        assert(std::abs(std::sqrt(dx * dx + dz * dz) - radius) < 1e-4f);
    }

    assert(horizontalDistanceSquared({0, 0, 0}, {3, 10, 4}) == 25);
    assert(isWithinRange({0, 0, 0}, {3, 10, 4}, 5.0f));
    assert(!isWithinRange({0, 0, 0}, {3, 10, 4}, 4.9f));
    assert(isWithinRange({0, 0, 0}, {0, 100, 0}, 1.0f));
    assert(!isWithinRange({0, 0, 0}, {3, 0, 4}, 0.0f));

    // Reach is measured to the hitbox surface from the player's center, not
    // corner-to-corner between AABBs.
    const bettertools::sdk::AABB playerBox{{-0.3f, 0.0f, -0.3f}, {0.3f, 1.8f, 0.3f}};
    const bettertools::sdk::AABB targetBox{{0.0f, 0.0f, 0.0f}, {1.0f, 2.0f, 1.0f}};
    assert(horizontalDistanceToBoxSquared({0, 0, 0}, playerBox) == 0);
    assert(horizontalDistanceToBoxSquared({3, 0, 0}, targetBox) == 4);
    assert(horizontalDistanceToBoxSquared({3, 0, 3}, targetBox) == 8);
    assert(isWithinBoxRange({0, 0, 0}, targetBox, 3.0f));
    assert(isWithinBoxRange({2.5f, 0, 0}, targetBox, 3.0f));
    assert(isWithinBoxRange({4.0f, 0, 0}, targetBox, 3.0f)); // exactly at the boundary (3.0 blocks)
    assert(!isWithinBoxRange({4.5f, 0, 0}, targetBox, 3.0f));
    assert(!isWithinBoxRange({0, 0, 0}, targetBox, 0.0f));
}
