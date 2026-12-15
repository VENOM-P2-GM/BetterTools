#include "modules/visual/blockoutline_geometry.hpp"
#include <cassert>
#include <cmath>

int main() {
    using namespace blockoutline;
    const auto box = makeBlockBox({-2, 5, 7}, 0.25f);
    assert(box.min.x == -2.25f && box.min.y == 4.75f && box.min.z == 6.75f);
    assert(box.max.x == -0.75f && box.max.y == 6.25f && box.max.z == 8.25f);

    const auto edges = boxEdges(box);
    assert(edges.size() == 12);
    assert(edges[0].from.x == box.min.x && edges[0].to.x == box.max.x);
    const auto beams = edgeBeams(box, 0.1f);
    assert(beams.size() == 12);
    assert(std::abs(beams[0].min.x - (box.min.x - 0.1f)) < 1e-6f);
    assert(std::abs(beams[0].max.x - (box.max.x + 0.1f)) < 1e-6f);
    for (const auto& beam : beams) {
        assert(beam.min.x < beam.max.x);
        assert(beam.min.y < beam.max.y);
        assert(beam.min.z < beam.max.z);
    }

    for (int facing = Down; facing <= East; ++facing) {
        assert(validFacing(facing));
        const auto face = boxFace(box, facing);
        for (const auto& point : face) {
            assert(point.x >= box.min.x && point.x <= box.max.x);
            assert(point.y >= box.min.y && point.y <= box.max.y);
            assert(point.z >= box.min.z && point.z <= box.max.z);
        }
    }
    assert(!validFacing(-1));
    assert(!validFacing(East + 1));
    const auto invalid = boxFace(box, 99);
    assert(invalid[0].x == 0 && invalid[0].y == 0 && invalid[0].z == 0);

    assert(hsvToRgb(0) == 0xFF0000u);
    assert(hsvToRgb(120) == 0x00FF00u);
    assert(hsvToRgb(240) == 0x0000FFu);
    assert(hsvToRgb(360) == hsvToRgb(0));
    assert(animatedRgb(0x123456u, false, 1.0, 0.2f) == 0x123456u);
    assert(animatedRgb(0, true, 0.0, 0.2f) == 0xFF0000u);
    assert(pulseMultiplier(false, 1.0, 0.2f) == 1.0f);
    assert(pulseMultiplier(true, 1.0, 0.2f) >= 0.42f);
    assert(clampedOpacity(2.0f, 2.0f) == 1.0f);
    assert(lineHalfWidth(2.0f) == 0.003f);
    assert(lineHalfWidth(12.0f) == 0.018f);
    assert(lineHalfWidth(100.0f) == lineHalfWidth(12.0f));
    assert(lineHalfWidth(std::nanf("")) == lineHalfWidth(2.0f));
    assert(needsBlending(1.0f, true));
    assert(!needsBlending(1.0f, false));
}
