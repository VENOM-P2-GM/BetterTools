#pragma once

#include <algorithm>
#include <array>
#include <chrono>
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

inline constexpr std::uint32_t ColorMinecraftName = 0xA0522Du;
inline constexpr std::uint32_t ColorMinecraftValue = 0x00AA00u;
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
inline constexpr std::uint32_t ColorGraphicsName = 0xFFAA00u;
inline constexpr std::uint32_t ColorGraphicsValue = 0x55FFFFu;
inline constexpr std::uint32_t ColorEntitiesName = 0xFF5555u;
inline constexpr std::uint32_t ColorEntitiesValue = 0xFFFF55u;
inline constexpr std::uint32_t ColorServerName = 0xAAAAAAu;
inline constexpr std::uint32_t ColorServerValue = 0xFFFF55u;
inline constexpr std::uint32_t ColorSystemName = 0xFFAA00u;
inline constexpr std::uint32_t ColorSystemValue = 0x55FFFFu;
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

struct WorldPosition {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

inline bool finitePosition(const WorldPosition& position) noexcept {
    return std::isfinite(position.x) && std::isfinite(position.y) && std::isfinite(position.z);
}

inline std::optional<WorldPosition> resolvePlayerWorldPosition(
    const WorldPosition& actorPosition,
    const WorldPosition& boundsMin,
    const WorldPosition& boundsMax) noexcept {
    const bool validBounds = finitePosition(boundsMin) && finitePosition(boundsMax) &&
        boundsMax.x > boundsMin.x && boundsMax.y > boundsMin.y && boundsMax.z > boundsMin.z;
    if (validBounds) {
        const WorldPosition resolved{
            std::isfinite(actorPosition.x) ? actorPosition.x : boundsMin.x * 0.5f + boundsMax.x * 0.5f,
            boundsMin.y,
            std::isfinite(actorPosition.z) ? actorPosition.z : boundsMin.z * 0.5f + boundsMax.z * 0.5f,
        };
        if (finitePosition(resolved)) return resolved;
    }

    // Retain the native actor position when no usable world-space AABB exists.
    if (finitePosition(actorPosition)) return actorPosition;
    return std::nullopt;
}

struct ChunkCoordinates {
    int chunkX = 0;
    int chunkY = 0;
    int chunkZ = 0;
    int relativeX = 0;
    int relativeY = 0;
    int relativeZ = 0;
};

inline int floorDivide16(int coordinate) noexcept {
    int quotient = coordinate / 16;
    if (coordinate % 16 < 0) --quotient;
    return quotient;
}

inline std::optional<ChunkCoordinates> chunkCoordinates(const BlockPosition& block) {
    const int chunkX = floorDivide16(block.x);
    const int chunkY = floorDivide16(block.y);
    const int chunkZ = floorDivide16(block.z);
    return ChunkCoordinates{
        chunkX, chunkY, chunkZ,
        block.x - chunkX * 16,
        block.y - chunkY * 16,
        block.z - chunkZ * 16,
    };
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

inline const char* blockFace(int face) noexcept {
    switch (face) {
        case 0: return "Down";
        case 1: return "Up";
        case 2: return "North";
        case 3: return "South";
        case 4: return "West";
        case 5: return "East";
        default: return "Unknown";
    }
}

inline int brightnessToLightLevel(float brightness, int dimensionId) noexcept {
    if (!std::isfinite(brightness)) return 0;
    const float ambient = dimensionId == 1 ? 0.1f : 0.0f;
    const float normalized = std::clamp((brightness - ambient) / (1.0f - ambient), 0.0f, 1.0f);
    const float level = (3.0f * normalized) / (1.0f + 2.0f * normalized);
    return std::clamp(static_cast<int>(std::lround(level * 15.0f)), 0, 15);
}

struct WorldClock {
    int day = 1;
    int hour = 6;
    int minute = 0;
};

inline WorldClock worldClock(std::int64_t ticks) noexcept {
    ticks = std::max<std::int64_t>(0, ticks);
    const std::int64_t ticksInDay = ticks % 24000;
    const int clockTicks = static_cast<int>((ticksInDay + 6000) % 24000);
    return {
        static_cast<int>(std::min<std::int64_t>(ticks / 24000 + 1, std::numeric_limits<int>::max())),
        clockTicks / 1000,
        ((clockTicks % 1000) * 60) / 1000,
    };
}

inline std::string formatWorldClock(std::int64_t ticks) {
    const auto time = worldClock(ticks);
    char text[64];
    std::snprintf(text, sizeof(text), "Day %d  %02d:%02d", time.day, time.hour, time.minute);
    return text;
}

inline const char* weatherName(float rainLevel, float lightningLevel) noexcept {
    if (std::isfinite(lightningLevel) && lightningLevel > 0.2f) return "Thunder";
    if (std::isfinite(rainLevel) && rainLevel > 0.2f) return "Rain";
    return "Clear";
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

class HighestBlockScanner {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr int QueriesPerBatch = 32;
    static constexpr auto BatchInterval = std::chrono::milliseconds(250);
    static constexpr auto RefreshInterval = std::chrono::seconds(3);

    struct Column {
        const void* player = nullptr;
        const void* source = nullptr;
        int dimension = -1;
        int x = 0;
        int z = 0;
        int minY = 0;
        int maxY = 0;
        friend bool operator==(const Column&, const Column&) = default;
    };

    struct Result {
        bool hasHighest = false;
        bool scanning = false;
        int y = 0;
    };

    void reset() noexcept { *this = HighestBlockScanner{}; }

    template <class IsSolid>
    Result update(const Column& column, Clock::time_point now, IsSolid&& isSolid) {
        if (column.maxY <= column.minY || column.maxY - column.minY > 4096 ||
            column.minY < -2048 || column.maxY > 2048) {
            reset();
            return {};
        }

        if (!mHasColumn || !(column == mColumn)) {
            mColumn = column;
            mHasColumn = true;
            startScan(column);
        } else if (mComplete) {
            if (now < mFinishedAt || now - mFinishedAt < RefreshInterval) {
                return {mHasHighest, false, mHighestY};
            }
            startScan(column);
        }

        if (mLastBatch.time_since_epoch().count() != 0 &&
            (now < mLastBatch || now - mLastBatch < BatchInterval)) {
            return {mHasHighest, !mComplete, mHighestY};
        }
        mLastBatch = now;

        for (int queried = 0; mScanning && queried < QueriesPerBatch; ++queried) {
            const int y = mNextY--;
            if (isSolid(column.x, y, column.z)) {
                mHasHighest = true;
                mHighestY = y;
                finish(now);
            } else if (mNextY < column.minY) {
                mHasHighest = false;
                finish(now);
            }
        }
        return {mHasHighest, !mComplete, mHighestY};
    }

private:
    void startScan(const Column& column) noexcept {
        mNextY = column.maxY - 1;
        mHasHighest = false;
        mScanning = true;
        mComplete = false;
        mLastBatch = {};
    }

    void finish(Clock::time_point now) noexcept {
        mScanning = false;
        mComplete = true;
        mFinishedAt = now;
    }

    Column mColumn{};
    bool mHasColumn = false;
    bool mScanning = false;
    bool mComplete = false;
    bool mHasHighest = false;
    int mHighestY = 0;
    int mNextY = 0;
    Clock::time_point mLastBatch{};
    Clock::time_point mFinishedAt{};
};

} // namespace betterf3::data
