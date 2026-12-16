#pragma once

#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

namespace betterf3::data {

struct BlockPosition {
    int x = 0;
    int y = 0;
    int z = 0;
};

inline std::optional<int> floorCoordinate(float value) {
    if (!std::isfinite(value)) return std::nullopt;
    const double floored = std::floor(static_cast<double>(value));
    if (floored < static_cast<double>(std::numeric_limits<int>::min()) ||
        floored > static_cast<double>(std::numeric_limits<int>::max())) return std::nullopt;
    return static_cast<int>(floored);
}

inline std::optional<BlockPosition> blockPosition(float x, float y, float z) {
    const auto blockX = floorCoordinate(x);
    const auto blockY = floorCoordinate(y);
    const auto blockZ = floorCoordinate(z);
    if (!blockX || !blockY || !blockZ) return std::nullopt;
    return BlockPosition{*blockX, *blockY, *blockZ};
}

inline int chunkCoordinate(int blockCoordinate) {
    int chunk = blockCoordinate / 16;
    if (blockCoordinate % 16 < 0) --chunk;
    return chunk;
}

inline const char* facing(float yaw) {
    if (!std::isfinite(yaw)) return "Unknown";
    float normalized = std::fmod(yaw, 360.0f);
    if (normalized < 0.0f) normalized += 360.0f;
    const auto sector = static_cast<int>(std::floor((normalized + 45.0f) / 90.0f)) % 4;
    static constexpr std::array<const char*, 4> names{"South", "West", "North", "East"};
    return names[static_cast<std::size_t>(sector)];
}

inline std::string formatCoordinates(float x, float y, float z) {
    char text[112];
    std::snprintf(text, sizeof(text), "%.2f, %.2f, %.2f",
                  static_cast<double>(x), static_cast<double>(y), static_cast<double>(z));
    return text;
}

inline std::string formatRotation(float yaw, float pitch) {
    char text[80];
    std::snprintf(text, sizeof(text), "Yaw %.1f / Pitch %.1f",
                  static_cast<double>(yaw), static_cast<double>(pitch));
    return text;
}

inline float approximateTextWidth(std::string_view text, float fontSize) {
    float advance = 0.0f;
    for (const unsigned char character : text) {
        if (character == ' ') advance += 0.34f;
        else if (character == 'i' || character == 'l' || character == 'I' ||
                 character == '.' || character == ',' || character == ':' ||
                 character == ';' || character == '!' || character == '|') advance += 0.31f;
        else if (character == 'M' || character == 'W') advance += 0.78f;
        else advance += 0.56f;
    }
    return advance * fontSize;
}

} // namespace betterf3::data
