#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace betterf3::data {

inline constexpr std::uint32_t ColorFpsHigh = 0x55FF55u;
inline constexpr std::uint32_t ColorFpsMedium = 0xFFFF55u;
inline constexpr std::uint32_t ColorFpsLow = 0xFF5555u;
inline constexpr std::uint32_t ColorCoordsName = 0xFF5555u;
inline constexpr std::uint32_t ColorCoordX = 0xFF5555u;
inline constexpr std::uint32_t ColorCoordY = 0x55FF55u;
inline constexpr std::uint32_t ColorCoordZ = 0x55FFFFu;
inline constexpr std::uint32_t ColorLocationName = 0x00AA00u;
inline constexpr std::uint32_t ColorLocationValue = 0x55FFFFu;
inline constexpr std::uint32_t ColorChunksName = 0x00AAFFu;
inline constexpr std::uint32_t ColorChunksValue = 0xFFFF55u;
inline constexpr std::uint32_t ColorTargetName = 0x00AAFFu;
inline constexpr std::uint32_t ColorTargetValue = 0xFFFF55u;
inline constexpr std::uint32_t ColorWhite = 0xFFFFFFu;
inline constexpr std::uint32_t ColorDefaultBackground = 0x505050u;
inline constexpr float DefaultBackgroundOpacity = 0.44f;

inline std::uint32_t fpsColor(int fps) noexcept {
    if (fps >= 60) return ColorFpsHigh;
    if (fps >= 30) return ColorFpsMedium;
    return ColorFpsLow;
}

struct DebugSpan {
    std::string text;
    std::uint32_t color = ColorWhite;
};

struct DebugLine {
    std::vector<DebugSpan> spans;

    bool empty() const noexcept { return spans.empty(); }

    void add(std::string text, std::uint32_t color) {
        if (!text.empty()) spans.push_back({std::move(text), color & 0x00FFFFFFu});
    }

    float measureWidth(float fontSize) const noexcept;
};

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

inline std::string formatCoordinate(float value) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.3f", static_cast<double>(value));
    return text;
}

inline std::string formatCoordinates(float x, float y, float z) {
    char text[112];
    std::snprintf(text, sizeof(text), "%.3f, %.3f, %.3f",
                  static_cast<double>(x), static_cast<double>(y), static_cast<double>(z));
    return text;
}

inline std::string formatRotation(float yaw, float pitch) {
    char text[80];
    std::snprintf(text, sizeof(text), "Yaw: %.1f  Pitch: %.1f",
                  static_cast<double>(yaw), static_cast<double>(pitch));
    return text;
}

inline float approximateTextWidth(std::string_view text, float fontSize) {
    float advance = 0.0f;
    for (const unsigned char character : text) {
        if ((character & 0xC0u) == 0x80u) continue;
        if (character == ' ') advance += 0.34f;
        else if (character == 'i' || character == 'l' || character == 'I' ||
                 character == '.' || character == ',' || character == ':' ||
                 character == ';' || character == '!' || character == '|') advance += 0.31f;
        else if (character == 'M' || character == 'W') advance += 0.78f;
        else if (character >= 0xC0u) advance += 0.72f;
        else advance += 0.56f;
    }
    return advance * fontSize;
}

inline float DebugLine::measureWidth(float fontSize) const noexcept {
    float width = 0.0f;
    for (const auto& span : spans) width += approximateTextWidth(span.text, fontSize);
    return width;
}

inline float columnWidth(const std::vector<DebugLine>& lines, float fontSize, float horizontalPadding) {
    float contentWidth = 0.0f;
    for (const auto& line : lines) contentWidth = std::max(contentWidth, line.measureWidth(fontSize));
    return contentWidth > 0.0f ? contentWidth + horizontalPadding * 2.0f : 0.0f;
}

inline float columnHeight(const std::vector<DebugLine>& lines, float lineHeight, float spacerScale = 0.55f) {
    float height = 0.0f;
    for (const auto& line : lines) height += line.empty() ? lineHeight * spacerScale : lineHeight;
    return height;
}

inline std::uint32_t shadowColor(std::uint32_t color) noexcept {
    const std::uint32_t alpha = color & 0xFF000000u;
    const std::uint32_t rgb = (color & 0x00FCFCFCu) >> 2;
    return alpha | rgb;
}

} // namespace betterf3::data
