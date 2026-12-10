#pragma once

#include <bettertools/sdk/Types.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace bettertools::hitbox {
using sdk::Vec3;

struct Box { Vec3 min, max; };

inline Vec3 sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline Vec3 add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline Vec3 scale(Vec3 p, float s) { return {p.x * s, p.y * s, p.z * s}; }
inline float squared(Vec3 p) { return p.x * p.x + p.y * p.y + p.z * p.z; }

inline Box interpolate(Box from, Box to, float fraction) {
    const float t = std::clamp(fraction, 0.0f, 1.0f);
    return {add(from.min, scale(sub(to.min, from.min), t)),
            add(from.max, scale(sub(to.max, from.max), t))};
}

// Each changed sample starts its own blend; no dependency on local-player ticks.
struct Sample {
    Box previous{}, current{};
    double changedAt = 0;
    bool initialized = false;

    Box update(Box next, double now) {
        if (!initialized || now - changedAt > 0.25 || squared(sub(current.min, next.min)) > 16.0f) {
            previous = current = next;
            changedAt = now;
            initialized = true;
        } else if (squared(sub(current.min, next.min)) || squared(sub(current.max, next.max))) {
            previous = interpolate(previous, current, float((now - changedAt) / 0.05));
            current = next;
            changedAt = now;
        }
        return interpolate(previous, current, float((now - changedAt) / 0.05));
    }
};

inline float distanceToBoxSquared(Vec3 point, Box box) {
    const Vec3 closest{std::clamp(point.x, box.min.x, box.max.x),
                       std::clamp(point.y, box.min.y, box.max.y),
                       std::clamp(point.z, box.min.z, box.max.z)};
    return squared(sub(point, closest));
}

// Traverse only cells crossed between the camera and the target. The start
// and end cells are excluded (the camera or entity can overlap a block).
template <class IsSolid>
bool occluded(Vec3 start, Vec3 end, IsSolid isSolid) {
    const float from[]{start.x, start.y, start.z};
    const float to[]{end.x, end.y, end.z};
    int cell[3], target[3], direction[3];
    float boundary[3], stride[3];
    for (int i = 0; i < 3; ++i) {
        if (!std::isfinite(from[i]) || !std::isfinite(to[i]) ||
            std::abs(from[i]) > 3e7f || std::abs(to[i]) > 3e7f) return false;
        cell[i] = static_cast<int>(std::floor(from[i]));
        target[i] = static_cast<int>(std::floor(to[i]));
        const float delta = to[i] - from[i];
        direction[i] = (delta > 0) - (delta < 0);
        stride[i] = delta != 0 ? 1 / std::abs(delta) : std::numeric_limits<float>::infinity();
        boundary[i] = delta != 0 ? (cell[i] + (delta > 0) - from[i]) / delta : stride[i];
    }
    for (int step = 0; step < 512; ++step) {
        const float next = std::min({boundary[0], boundary[1], boundary[2]});
        if (next >= 1.0f) return false;
        for (int i = 0; i < 3; ++i) {
            if (boundary[i] == next) {
                cell[i] += direction[i];
                boundary[i] += stride[i];
            }
        }
        if (cell[0] == target[0] && cell[1] == target[1] && cell[2] == target[2]) return false;
        if (isSolid(sdk::BlockPos{cell[0], cell[1], cell[2]})) return true;
    }
    return false;
}

inline std::array<Vec3, 8> ribbon(Vec3 a, Vec3 b, Vec3 camera, float halfWidth) {
    const Vec3 d = sub(b, a);
    const Vec3 view = sub(camera, scale(add(a, b), 0.5f));
    const Vec3 normal{d.y * view.z - d.z * view.y, d.z * view.x - d.x * view.z,
                      d.x * view.y - d.y * view.x};
    const float length = std::sqrt(squared(normal));
    const Vec3 n = length > 1e-6f ? scale(normal, halfWidth / length) : Vec3{};
    const Vec3 ap = add(a, n), am = sub(a, n), bp = add(b, n), bm = sub(b, n);
    // Mode 1 consumes independent quads, not triangle lists.
    return {ap, am, bm, bp, bp, bm, am, ap};
}
}
