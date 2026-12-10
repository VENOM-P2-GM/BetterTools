#pragma once

#include <bettertools/sdk/Types.hpp>
#include <algorithm>
#include <cmath>

namespace bettertools::hitrange {

using sdk::Vec3;

// Number of line segments used to approximate a circle with the given
// radius. Segment spacing stays near 0.25 blocks, so small and large circles
// look consistent without emitting an unreasonable number of vertices.
inline int circleSegments(float radius) {
    if (!std::isfinite(radius) || radius <= 0.0f) return 32;
    constexpr float spacing = 0.25f;
    const float segments = 6.2831853f * radius / spacing;
    return static_cast<int>(std::clamp(segments, 32.0f, 128.0f));
}

// A point on the flat circle at the given angle (radians). The circle lies
// on the ground (Y is the center's Y), matching the hit-range overlay look.
inline Vec3 circlePoint(Vec3 center, float radius, float angle) {
    return {center.x + radius * std::cos(angle),
            center.y,
            center.z + radius * std::sin(angle)};
}

// Squared horizontal distance between two positions. Attack reach is measured
// on the ground plane, so Y is ignored.
inline float horizontalDistanceSquared(Vec3 a, Vec3 b) {
    const float dx = a.x - b.x;
    const float dz = a.z - b.z;
    return dx * dx + dz * dz;
}

// Whether the target lies within the given attack range of the origin.
inline bool isWithinRange(Vec3 origin, Vec3 target, float range) {
    if (!std::isfinite(range) || range <= 0.0f) return false;
    return horizontalDistanceSquared(origin, target) <= range * range;
}

// Squared horizontal distance from a point to the closest point of an AABB.
// The game's attack reach is measured from the player's position to the
// target's hitbox surface, not center-to-center, so indicators must use this
// to avoid false "out of range" verdicts.
inline float horizontalDistanceToBoxSquared(Vec3 origin, const sdk::AABB& box) {
    const float cx = std::clamp(origin.x, box.min.x, box.max.x);
    const float cz = std::clamp(origin.z, box.min.z, box.max.z);
    const float dx = origin.x - cx;
    const float dz = origin.z - cz;
    return dx * dx + dz * dz;
}

// Whether the target hitbox lies within the given attack range of the origin.
inline bool isWithinBoxRange(Vec3 origin, const sdk::AABB& box, float range) {
    if (!std::isfinite(range) || range <= 0.0f) return false;
    return horizontalDistanceToBoxSquared(origin, box) <= range * range;
}

}
