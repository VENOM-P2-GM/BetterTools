#include "modules/visual/HitboxGeometry.hpp"
#include <cassert>
#include <cmath>

using namespace bettertools::hitbox;

int main() {
    Sample sample;
    assert(sample.update({{0, 0, 0}, {1, 1, 1}}, 0).min.x == 0);
    assert(sample.update({{1, 0, 0}, {2, 1, 1}}, 0.05).min.x == 0);
    assert(std::abs(sample.update({{1, 0, 0}, {2, 1, 1}}, 0.075).min.x - 0.5f) < 0.001f);
    assert(sample.update({{1, 0, 0}, {2, 1, 1}}, 0.12).min.x == 1);
    assert(sample.update({{20, 0, 0}, {21, 1, 1}}, 0.15).min.x == 20);
    const auto vertices = ribbon({0, 0, 0}, {1, 0, 0}, {0, 0, 5}, 0.1f);
    assert(std::abs(squared(sub(vertices[0], vertices[1])) - 0.04f) < 0.001f);
    static_assert(vertices.size() == 8);
    for (int i = 0; i < 4; ++i) assert(squared(sub(vertices[i], vertices[7 - i])) == 0);
    assert(distanceToBoxSquared({0.5f, 0.5f, 0.5f}, {{0, 0, 0}, {1, 1, 1}}) == 0);
    assert(distanceToBoxSquared({2, 2, 1}, {{0, 0, 0}, {1, 1, 1}}) == 2);
    const auto wall = [](auto pos) { return pos.x == 0; };
    assert(occluded({-2.5f, 0.5f, 0.5f}, {2.5f, 0.5f, 0.5f}, wall));
    assert(occluded({2.5f, 0.5f, 0.5f}, {-2.5f, 0.5f, 0.5f}, wall));
    assert(!occluded({-2.5f, 0.5f, 0.5f}, {0.5f, 0.5f, 0.5f}, wall));
}
