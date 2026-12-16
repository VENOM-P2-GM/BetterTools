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
    const auto screenshotBlock = blockPosition(-3.300f, 33.0f, -6.497f);
    assert(screenshotBlock && screenshotBlock->x == -4 && screenshotBlock->y == 33 && screenshotBlock->z == -7);

    // Regression case: the native actor origin is above the feet, but the
    // game's displayed block position uses the AABB's minimum Y.
    const WorldPosition actorPosition{40.453f, -58.380f, -8.453f};
    const auto feetPosition = resolvePlayerWorldPosition(
        actorPosition,
        WorldPosition{40.153f, -59.999f, -8.753f},
        WorldPosition{40.753f, -58.199f, -8.153f});
    assert(feetPosition);
    assert(feetPosition->x == actorPosition.x && feetPosition->y == -59.999f &&
           feetPosition->z == actorPosition.z);
    const auto actorOriginBlock = blockPosition(actorPosition.x, actorPosition.y, actorPosition.z);
    const auto feetBlock = blockPosition(feetPosition->x, feetPosition->y, feetPosition->z);
    assert(actorOriginBlock && actorOriginBlock->y == -59);
    assert(feetBlock && feetBlock->x == 40 && feetBlock->y == -60 && feetBlock->z == -9);

    const auto nativeFallback = resolvePlayerWorldPosition(actorPosition, WorldPosition{}, WorldPosition{});
    assert(nativeFallback && nativeFallback->x == actorPosition.x &&
           nativeFallback->y == actorPosition.y && nativeFallback->z == actorPosition.z);

    assert(chunkCoordinate(0) == 0);
    assert(chunkCoordinate(15) == 0);
    assert(chunkCoordinate(16) == 1);
    assert(chunkCoordinate(-1) == -1);
    assert(chunkCoordinate(-16) == -1);
    assert(chunkCoordinate(-17) == -2);
    const auto chunk = chunkCoordinates(BlockPosition{-1, -65, 16});
    assert(chunk);
    assert(chunk->chunkX == -1 && chunk->chunkY == -5 && chunk->chunkZ == 1);
    assert(chunk->relativeX == 15 && chunk->relativeY == 15 && chunk->relativeZ == 0);

    assert(std::string_view(facing(0.0f)) == "South");
    assert(std::string_view(facing(90.0f)) == "West");
    assert(std::string_view(facing(180.0f)) == "North");
    assert(std::string_view(facing(270.0f)) == "East");
    assert(std::string_view(facing(-90.0f)) == "East");
    assert(std::string_view(facing(360.0f)) == "South");
    assert(std::string_view(facing(std::numeric_limits<float>::quiet_NaN())) == "Unknown");

    assert(formatCoordinate(-2.5f) == "-2.500");
    assert(formatCoordinates(1.25f, 64.0f, -2.5f) == "1.250, 64.000, -2.500");
    assert(formatRotation(90.0f, -15.26f) == "Yaw: 90.0  Pitch: -15.3");
    assert(std::string_view(blockFace(1)) == "Up");
    assert(std::string_view(blockFace(5)) == "East");
    assert(std::string_view(blockFace(9)) == "Unknown");
    assert(brightnessToLightLevel(0.0f, 0) == 0);
    assert(brightnessToLightLevel(1.0f, 0) == 15);
    assert(brightnessToLightLevel(0.1f, 1) == 0);
    assert(brightnessToLightLevel(1.0f, 1) == 15);
    assert(formatWorldClock(0) == "Day 1  06:00");
    assert(formatWorldClock(6000) == "Day 1  12:00");
    assert(formatWorldClock(12000) == "Day 1  18:00");
    assert(formatWorldClock(18000) == "Day 1  00:00");
    assert(formatWorldClock(24000) == "Day 2  06:00");
    assert(std::string_view(weatherName(0.4f, 0.0f)) == "Rain");
    assert(std::string_view(weatherName(0.0f, 0.5f)) == "Thunder");
    assert(std::string_view(weatherName(0.0f, 0.0f)) == "Clear");
    assert(fpsColor(60) == ColorFpsHigh);
    assert(fpsColor(30) == ColorFpsMedium);
    assert(fpsColor(29) == ColorFpsLow);
    assert(approximateTextWidth("FPS", 10.0f) > 0.0f);
    assert(approximateTextWidth("WWW", 10.0f) > approximateTextWidth("iii", 10.0f));
    assert(std::abs(approximateTextWidth("é", 10.0f) - 7.2f) < 0.001f);
    assert(shadowColor(0xFF55FFFFu) == 0xFF153F3Fu);

    HighestBlockScanner scanner;
    int player = 1;
    int source = 2;
    const HighestBlockScanner::Column column{&player, &source, 0, -3, 7, -64, 320};
    const auto firstScan = HighestBlockScanner::Clock::time_point{} + std::chrono::seconds(1);
    HighestBlockScanner::Result highest{};
    int solidQueries = 0;
    for (int batch = 0; batch < 8; ++batch) {
        highest = scanner.update(column, firstScan + std::chrono::milliseconds(batch * 250),
            [&](int x, int y, int z) {
                ++solidQueries;
                assert(x == -3 && z == 7);
                return y == 73;
            });
    }
    assert(highest.hasHighest && highest.y == 73);
    const int queriesAtCompletion = solidQueries;
    highest = scanner.update(column, firstScan + std::chrono::seconds(3),
        [&](int, int, int) { ++solidQueries; return false; });
    assert(highest.hasHighest && highest.y == 73);
    assert(solidQueries == queriesAtCompletion);

    std::vector<DebugLine> lines;
    DebugLine coordinates;
    coordinates.add("XYZ: ", ColorCoordsName);
    coordinates.add("1.000", ColorCoordX);
    lines.push_back(std::move(coordinates));
    lines.emplace_back();
    DebugLine fps;
    fps.add("60 fps", fpsColor(60));
    lines.push_back(std::move(fps));
    assert(lines.front().measureWidth(14.0f) > 0.0f);
    assert(columnWidth(lines, 14.0f, 4.0f) > lines.front().measureWidth(14.0f));
    assert(std::abs(columnHeight(lines, 20.0f) - 51.0f) < 0.001f);
}
