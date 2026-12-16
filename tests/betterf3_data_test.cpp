#include "modules/hud/betterf3_data.hpp"

#include <cassert>
#include <cmath>
#include <limits>

int main() {
    using namespace betterf3::data;

    assert(floorCoordinate(0.0f) == 0);
    assert(floorCoordinate(12.99f) == 12);
    assert(floorCoordinate(-0.01f) == -1);
    assert(floorCoordinate(-12.99f) == -13);
    assert(!floorCoordinate(std::numeric_limits<float>::quiet_NaN()));
    assert(!floorCoordinate(std::numeric_limits<float>::infinity()));
    assert(!floorCoordinate(static_cast<float>(std::numeric_limits<int>::max())));

    const auto position = blockPosition(-0.25f, 64.0f, 16.99f);
    assert(position);
    assert(position->x == -1 && position->y == 64 && position->z == 16);
    assert(!blockPosition(1.0f, std::numeric_limits<float>::infinity(), 2.0f));

    assert(chunkCoordinate(0) == 0);
    assert(chunkCoordinate(15) == 0);
    assert(chunkCoordinate(16) == 1);
    assert(chunkCoordinate(-1) == -1);
    assert(chunkCoordinate(-16) == -1);
    assert(chunkCoordinate(-17) == -2);

    assert(std::string_view(facing(0.0f)) == "South");
    assert(std::string_view(facing(90.0f)) == "West");
    assert(std::string_view(facing(180.0f)) == "North");
    assert(std::string_view(facing(270.0f)) == "East");
    assert(std::string_view(facing(-90.0f)) == "East");
    assert(std::string_view(facing(360.0f)) == "South");
    assert(std::string_view(facing(std::numeric_limits<float>::quiet_NaN())) == "Unknown");

    assert(formatCoordinates(1.25f, 64.0f, -2.5f) == "1.25, 64.00, -2.50");
    assert(formatRotation(90.0f, -15.26f) == "Yaw 90.0 / Pitch -15.3");
    assert(approximateTextWidth("FPS", 10.0f) > 0.0f);
    assert(approximateTextWidth("WWW", 10.0f) > approximateTextWidth("iii", 10.0f));
}
