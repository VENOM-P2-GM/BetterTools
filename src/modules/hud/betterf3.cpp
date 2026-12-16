#include "betterf3.hpp"
#include "betterf3_data.hpp"

#include "core/GameHooks.hpp"
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <bettertools/sdk/world/BlockSource.hpp>
#include <bettertools/sdk/world/HitResult.hpp>
#include <bettertools/sdk/world/Level.hpp>
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr char HudPositionX[] = "hudPosX";
constexpr char HudPositionY[] = "hudPosY";
constexpr char HudRightPositionX[] = "hudPosRightX";
constexpr char HudRightPositionY[] = "hudPosRightY";
constexpr char HudStyleVersion[] = "m_betterF3StyleVersion";
constexpr char HudElementId[] = "bettertools.betterf3.panel";
constexpr char HudTargetElementId[] = "bettertools.betterf3.target";
constexpr float SpacerScale = 0.55f;
constexpr float FallbackSurfaceWidth = 1920.0f;

enum class ColorRole {
    Label,
    Value,
    Emphasis,
};

struct TextTheme {
    bool classicColors = true;
    bool whiteText = false;
    std::uint32_t accent = 0x55D7FFu;
    std::uint32_t label = 0xAEBECDu;
    std::uint32_t value = 0xF0F4F8u;
};

using DebugLine = betterf3::data::DebugLine;
using GetLocalPlayerFn = bettertools::sdk::Player* (*)(bettertools::sdk::ClientInstance*);
using GetDimensionIdFn = int (*)(bettertools::sdk::BlockSource*);
GetLocalPlayerFn getLocalPlayer = nullptr;
GetDimensionIdFn getDimensionId = nullptr;

bool usablePointer(const void* pointer) {
    return reinterpret_cast<std::uintptr_t>(pointer) >= 0x1000;
}

std::uint32_t parseColor(std::string_view text, std::uint32_t fallback) {
    if (text.starts_with('#')) text.remove_prefix(1);
    if (text.size() != 6 && text.size() != 8) return fallback;
    std::uint32_t value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (error != std::errc{} || end != text.data() + text.size()) return fallback;
    return text.size() == 6 ? 0xFF000000u | value : value;
}

std::uint32_t withOpacity(std::uint32_t color, float opacity) {
    const auto alpha = static_cast<std::uint32_t>(std::lround(std::clamp(opacity, 0.0f, 1.0f) * 255.0f));
    return (alpha << 24) | (color & 0x00FFFFFFu);
}

std::uint32_t styledColor(const TextTheme& theme, std::uint32_t reference, ColorRole role) {
    if (theme.whiteText) return betterf3::data::ColorWhite;
    if (theme.classicColors) return reference;
    switch (role) {
        case ColorRole::Label: return theme.label;
        case ColorRole::Emphasis: return theme.accent;
        case ColorRole::Value: return theme.value;
    }
    return theme.value;
}

std::string dimensionLabel(int dimensionId) {
    switch (dimensionId) {
        case -1: return "Unknown";
        case 0: return "Overworld";
        case 1: return "Nether";
        case 2: return "The End";
        default: return "Dimension " + std::to_string(dimensionId);
    }
}

std::string formatSpeed(float speed) {
    char text[64];
    std::snprintf(text, sizeof(text), "%.2f blocks/s", static_cast<double>(speed));
    return text;
}

void appendGroupSpacer(std::vector<DebugLine>& lines, bool hasPreviousGroup, bool enabled) {
    if (enabled && hasPreviousGroup && !lines.empty() && !lines.back().empty()) lines.emplace_back();
}

void addKeyValue(std::vector<DebugLine>& lines, std::string_view label, std::string value,
                 std::uint32_t labelColor, std::uint32_t valueColor) {
    DebugLine line;
    line.add(std::string(label) + ": ", labelColor);
    line.add(std::move(value), valueColor);
    lines.push_back(std::move(line));
}

void addRectangle(std::vector<pl::modmenu::DrawCommand>& commands,
                  float x, float y, float width, float height, std::uint32_t color) {
    pl::modmenu::DrawCommand command{};
    command.type = pl::modmenu::DrawCommandType::RectFilled;
    command.x = x;
    command.y = y;
    command.w = width;
    command.h = height;
    command.color = color;
    commands.push_back(std::move(command));
}

void addText(std::vector<pl::modmenu::DrawCommand>& commands,
             float x, float y, float size, float width, float height,
             std::uint32_t color, std::string text) {
    pl::modmenu::DrawCommand command{};
    command.type = pl::modmenu::DrawCommandType::Text;
    command.x = x;
    command.y = y;
    command.w = width + size * 2.0f;
    command.h = height;
    command.size = size;
    command.color = color;
    command.text = std::move(text);
    commands.push_back(std::move(command));
}

void drawColumn(std::vector<pl::modmenu::DrawCommand>& commands,
                const std::vector<DebugLine>& lines,
                float x, float y, float width, bool rightAligned,
                float fontSize, float lineHeight, float paddingX,
                bool drawBackground, std::uint32_t backgroundColor,
                bool shadowText, bool whiteText) {
    const float shadowOffset = std::max(1.0f, fontSize * 0.09f);
    for (const auto& line : lines) {
        if (line.empty()) {
            y += lineHeight * SpacerScale;
            continue;
        }

        const float textWidth = line.measureWidth(fontSize);
        const float rowWidth = textWidth + paddingX * 2.0f;
        const float rowX = rightAligned ? x + width - rowWidth : x;
        if (drawBackground) addRectangle(commands, rowX, y, rowWidth, lineHeight, backgroundColor);

        float cursorX = rowX + paddingX;
        for (const auto& span : line.spans) {
            const float spanWidth = betterf3::data::approximateTextWidth(span.text, fontSize);
            const std::uint32_t rgb = whiteText ? betterf3::data::ColorWhite : span.color;
            const std::uint32_t foreground = withOpacity(rgb, 1.0f);
            if (shadowText) {
                addText(commands, cursorX + shadowOffset, y + shadowOffset,
                        fontSize, spanWidth, lineHeight,
                        betterf3::data::shadowColor(foreground), span.text);
            }
            addText(commands, cursorX, y, fontSize, spanWidth, lineHeight, foreground, span.text);
            cursorX += spanWidth;
        }
        y += lineHeight;
    }
}

} // namespace

BetterF3Module::BetterF3Module()
    : Module("BetterF3", "A BetterF3-inspired debug overlay with color-coded live performance, coordinates, and world details.") {}

void BetterF3Module::onInit() {
    getLocalPlayer = reinterpret_cast<GetLocalPlayerFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::ClientInstanceGetLocalPlayer));
    getDimensionId = reinterpret_cast<GetDimensionIdFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::BlockSourceGetDimensionId));
}

BetterF3Module::Settings BetterF3Module::settings() const {
    std::lock_guard lock(m_mutex);
    return m_settings;
}

void BetterF3Module::updateFps(std::chrono::steady_clock::time_point now) {
    if (m_fpsWindowStart.time_since_epoch().count() == 0) {
        m_fpsWindowStart = now;
        m_fpsFrameCount = 1;
        return;
    }

    ++m_fpsFrameCount;
    const float elapsed = std::chrono::duration<float>(now - m_fpsWindowStart).count();
    if (elapsed < 0.5f) return;

    m_fps = elapsed > 0.0f
        ? static_cast<int>(std::lround(static_cast<float>(m_fpsFrameCount) / elapsed))
        : 0;
    m_fpsFrameCount = 0;
    m_fpsWindowStart = now;
}

void BetterF3Module::updateSpeed(const void* level, const bettertools::sdk::Vec3& position,
                                 std::chrono::steady_clock::time_point now) {
    if (!level || level != m_lastLevel || !m_hasSpeedSample) {
        m_lastLevel = level;
        m_lastPosition = position;
        m_lastSpeedSample = now;
        m_hasSpeedSample = level != nullptr;
        m_speed = 0.0f;
        return;
    }

    const float elapsed = std::chrono::duration<float>(now - m_lastSpeedSample).count();
    if (elapsed < 0.25f) return;

    if (elapsed > 2.0f) {
        m_speed = 0.0f;
    } else {
        const float dx = position.x - m_lastPosition.x;
        const float dy = position.y - m_lastPosition.y;
        const float dz = position.z - m_lastPosition.z;
        const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
        m_speed = std::isfinite(distance) ? distance / elapsed : 0.0f;
    }
    m_lastPosition = position;
    m_lastSpeedSample = now;
}

void BetterF3Module::submitEditor(float leftWidth, float leftHeight,
                                  float rightX, float rightY, float rightWidth, float rightHeight,
                                  bool showRight, const Settings& config) const {
    std::array<pl::modmenu::HudEditorElement, 2> elements{};
    const auto fillElement = [&](pl::modmenu::HudEditorElement& element, const char* id,
                                 const char* label, const char* keyX, const char* keyY,
                                 float x, float y, float width, float height) {
        element.elementId = id;
        element.displayName = label;
        element.positionKeyX = keyX;
        element.positionKeyY = keyY;
        element.x = x;
        element.y = y;
        element.width = std::max(1.0f, width);
        element.height = std::max(1.0f, height);
        element.gridSize = config.gridSize;
        element.gridGap = config.gridGap;
        element.snapThreshold = config.snapDistance;
        element.snapFlags =
            (config.snapGrid ? pl::modmenu::HudSnapGrid : pl::modmenu::HudSnapNone) |
            (config.snapElements ? pl::modmenu::HudSnapElements : pl::modmenu::HudSnapNone) |
            (config.snapCenter ? pl::modmenu::HudSnapScreenCenter : pl::modmenu::HudSnapNone);
    };

    fillElement(elements[0], HudElementId, "BetterF3", HudPositionX, HudPositionY,
                config.x, config.y, leftWidth, leftHeight);
    std::size_t count = 1;
    if (showRight) {
        fillElement(elements[1], HudTargetElementId, "BetterF3 Target",
                    HudRightPositionX, HudRightPositionY, rightX, rightY, rightWidth, rightHeight);
        count = 2;
    }
    pl::modmenu::submitHudEditorElements(moduleId, std::span(elements.data(), count));
}

void BetterF3Module::onFrame() {
    const Settings config = settings();
    const auto now = std::chrono::steady_clock::now();
    updateFps(now);

    auto surface = pl::modmenu::getHudSurfaceSize();
    const float surfaceWidth = surface.width > 16.0f && std::isfinite(surface.width)
        ? surface.width : FallbackSurfaceWidth;
    const float fontSize = std::clamp(config.textSize, 8.0f, 24.0f);
    const float lineHeight = std::ceil(fontSize * 1.38f);
    const float paddingX = std::max(3.0f, fontSize * 0.28f);
    const float marginX = std::max(6.0f, fontSize * 0.5f);
    const float sectionGap = std::max(8.0f, lineHeight * 0.55f);

    auto* client = static_cast<bettertools::sdk::ClientInstance*>(
        bettertools::core::gamehooks::clientInstance());
    auto* player = usablePointer(client) && getLocalPlayer ? getLocalPlayer(client) : nullptr;
    if (!usablePointer(player) || !usablePointer(player->stateVectorComponent())) {
        m_lastLevel = nullptr;
        m_hasSpeedSample = false;
        m_speed = 0.0f;
        pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});

        constexpr float placeholderLeftWidth = 176.0f;
        const float placeholderLeftHeight = lineHeight;
        const float placeholderRightWidth = betterf3::data::approximateTextWidth("Target: None", fontSize) +
                                            paddingX * 2.0f;
        float rightX = config.rightX >= 0.0f
            ? config.rightX : surfaceWidth - marginX - placeholderRightWidth;
        float rightY = config.rightY >= 0.0f ? config.rightY : config.y;
        if (config.showTarget && config.rightX < 0.0f &&
            rightX < config.x + placeholderLeftWidth + sectionGap) {
            rightX = config.x;
            rightY = std::max(rightY, config.y + placeholderLeftHeight + sectionGap);
        }
        submitEditor(placeholderLeftWidth, placeholderLeftHeight,
                     rightX, rightY, placeholderRightWidth, lineHeight,
                     config.showTarget, config);
        return;
    }

    const bettertools::sdk::Vec3 position = player->position();
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
        m_lastLevel = nullptr;
        m_hasSpeedSample = false;
        m_speed = 0.0f;
        pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});
        constexpr float placeholderLeftWidth = 176.0f;
        const float placeholderRightWidth = betterf3::data::approximateTextWidth("Target: None", fontSize) +
                                            paddingX * 2.0f;
        float rightX = config.rightX >= 0.0f
            ? config.rightX : surfaceWidth - marginX - placeholderRightWidth;
        float rightY = config.rightY >= 0.0f ? config.rightY : config.y;
        if (config.showTarget && config.rightX < 0.0f &&
            rightX < config.x + placeholderLeftWidth + sectionGap) {
            rightX = config.x;
            rightY = std::max(rightY, config.y + lineHeight + sectionGap);
        }
        submitEditor(placeholderLeftWidth, lineHeight,
                     rightX, rightY, placeholderRightWidth, lineHeight,
                     config.showTarget, config);
        return;
    }

    const bettertools::sdk::Vec2 rotation =
        usablePointer(player->rotationComponent()) ? player->rotation() : bettertools::sdk::Vec2{
            std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::quiet_NaN()};
    const bool hasRotation = std::isfinite(rotation.x) && std::isfinite(rotation.y);
    const auto block = betterf3::data::blockPosition(position.x, position.y, position.z);
    const void* level = player->level();
    updateSpeed(usablePointer(level) ? level : nullptr, position, now);

    int dimensionId = -1;
    auto* dimension = player->dimension();
    if (usablePointer(dimension)) {
        auto* region = dimension->blockSource();
        if (usablePointer(region) && getDimensionId) dimensionId = getDimensionId(region);
    }

    const TextTheme theme{
        config.classicColors,
        config.whiteText,
        parseColor(config.accentColor, 0xFF55D7FFu) & 0x00FFFFFFu,
        parseColor(config.labelColor, 0xFFAEBECDu) & 0x00FFFFFFu,
        parseColor(config.textColor, 0xFFF0F4F8u) & 0x00FFFFFFu,
    };
    const auto color = [&](std::uint32_t reference, ColorRole role) {
        return styledColor(theme, reference, role);
    };

    std::vector<DebugLine> leftLines;
    std::vector<DebugLine> rightLines;
    bool hasLeftGroup = false;

    if (config.showFps) {
        DebugLine line;
        line.add(std::to_string(m_fps) + " fps",
                 color(betterf3::data::fpsColor(m_fps), ColorRole::Emphasis));
        leftLines.push_back(std::move(line));
        hasLeftGroup = true;
    }

    const bool showBlock = config.showBlockCoordinates && block.has_value();
    const bool showChunk = config.showChunkCoordinates && block.has_value();
    const bool showCoordinateGroup = config.showCoordinates || showBlock || showChunk;
    if (showCoordinateGroup) {
        appendGroupSpacer(leftLines, hasLeftGroup, config.spaceModules);
        if (config.showCoordinates) {
            DebugLine line;
            line.add("XYZ: ", color(betterf3::data::ColorCoordsName, ColorRole::Label));
            line.add(betterf3::data::formatCoordinate(position.x) + "  ",
                     color(betterf3::data::ColorCoordX, ColorRole::Emphasis));
            line.add(betterf3::data::formatCoordinate(position.y) + "  ",
                     color(betterf3::data::ColorCoordY, ColorRole::Emphasis));
            line.add(betterf3::data::formatCoordinate(position.z),
                     color(betterf3::data::ColorCoordZ, ColorRole::Emphasis));
            leftLines.push_back(std::move(line));
        }
        if (showBlock) {
            DebugLine line;
            line.add("Block: ", color(betterf3::data::ColorCoordsName, ColorRole::Label));
            line.add(std::to_string(block->x) + "  ", color(betterf3::data::ColorCoordX, ColorRole::Emphasis));
            line.add(std::to_string(block->y) + "  ", color(betterf3::data::ColorCoordY, ColorRole::Emphasis));
            line.add(std::to_string(block->z), color(betterf3::data::ColorCoordZ, ColorRole::Emphasis));
            leftLines.push_back(std::move(line));
        }
        if (showChunk) {
            const int chunkX = betterf3::data::chunkCoordinate(block->x);
            const int chunkZ = betterf3::data::chunkCoordinate(block->z);
            DebugLine line;
            line.add("Chunk: ", color(betterf3::data::ColorChunksName, ColorRole::Label));
            line.add(std::to_string(chunkX) + ", " + std::to_string(chunkZ),
                     color(betterf3::data::ColorChunksValue, ColorRole::Emphasis));
            leftLines.push_back(std::move(line));
        }
        hasLeftGroup = true;
    }

    const bool showLocationGroup =
        (config.showFacing && hasRotation) || (config.showRotation && hasRotation) ||
        config.showDimension || config.showSpeed;
    if (showLocationGroup) {
        appendGroupSpacer(leftLines, hasLeftGroup, config.spaceModules);
        if (config.showFacing && hasRotation) {
            addKeyValue(leftLines, "Facing", betterf3::data::facing(rotation.y),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showRotation && hasRotation) {
            addKeyValue(leftLines, "Rotation", betterf3::data::formatRotation(rotation.y, rotation.x),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showDimension) {
            addKeyValue(leftLines, "Dimension", dimensionLabel(dimensionId),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showSpeed) {
            addKeyValue(leftLines, "Speed", formatSpeed(m_speed),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
    }

    if (config.showTarget) {
        std::string targetLabel = "Target";
        std::string targetValue = "None";
        auto* levelObject = player->level();
        auto* hit = usablePointer(levelObject) ? levelObject->storedHitResult() : nullptr;
        if (usablePointer(hit)) {
            if (hit->type() == 0) {
                const auto targetBlock = hit->blockPosition();
                targetLabel = "Targeted Block";
                targetValue = std::to_string(targetBlock.x) + ", " +
                              std::to_string(targetBlock.y) + ", " + std::to_string(targetBlock.z);
            } else if (hit->type() == 1) {
                targetLabel = "Targeted Entity";
                targetValue = "Entity";
            }
        }
        addKeyValue(rightLines, targetLabel, std::move(targetValue),
                    color(betterf3::data::ColorTargetName, ColorRole::Label),
                    color(betterf3::data::ColorTargetValue, ColorRole::Value));
    }

    const float leftWidth = betterf3::data::columnWidth(leftLines, fontSize, paddingX);
    const float leftHeight = betterf3::data::columnHeight(leftLines, lineHeight, SpacerScale);
    const float rightWidth = betterf3::data::columnWidth(rightLines, fontSize, paddingX);
    const float rightHeight = betterf3::data::columnHeight(rightLines, lineHeight, SpacerScale);
    float rightX = config.rightX >= 0.0f
        ? config.rightX : surfaceWidth - marginX - rightWidth;
    float rightY = config.rightY >= 0.0f ? config.rightY : config.y;
    if (!rightLines.empty() && config.rightX < 0.0f && !leftLines.empty() &&
        rightX < config.x + leftWidth + sectionGap) {
        rightX = config.x;
        rightY = std::max(rightY, config.y + leftHeight + sectionGap);
    }

    const std::uint32_t backgroundRgb = parseColor(
        config.backgroundColor, 0xFF000000u | betterf3::data::ColorDefaultBackground);
    const bool drawBackground = config.background && config.backgroundOpacity > 0.01f;
    const std::uint32_t backgroundColor = withOpacity(backgroundRgb, config.backgroundOpacity);
    std::vector<pl::modmenu::DrawCommand> commands;
    commands.reserve((leftLines.size() + rightLines.size()) * 8);
    if (!leftLines.empty()) {
        drawColumn(commands, leftLines, config.x, config.y, leftWidth, false,
                   fontSize, lineHeight, paddingX, drawBackground, backgroundColor,
                   config.shadowText, config.whiteText);
    }
    if (!rightLines.empty()) {
        drawColumn(commands, rightLines, rightX, rightY, rightWidth, true,
                   fontSize, lineHeight, paddingX, drawBackground, backgroundColor,
                   config.shadowText, config.whiteText);
    }

    pl::modmenu::submitDrawCommands(moduleId, commands);
    submitEditor(leftWidth, leftHeight, rightX, rightY, rightWidth, rightHeight,
                 config.showTarget, config);
}

void BetterF3Module::onDisable() {
    pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});
    pl::modmenu::submitHudEditorElements(moduleId, std::span<const pl::modmenu::HudEditorElement>{});
}

void BetterF3Module::onMenuRegistered() {
    using namespace pl::modmenu;
    ConfigSchemaBuilder schema;
    schema.defaultCategory("information")
        .category("information", "Information", "Choose which live debug values to display")
        .category("appearance", "Appearance", "Match the compact BetterF3 overlay style")
        .category("palette", "Custom Colors", "Used when Classic BetterF3 Colors is off")
        .category("editor", "HUD Editor", "Placement and snapping");

    const auto node = [](const char* key, const char* title, const char* category, ConfigControlTypeV2 type) {
        ConfigNodeV2 value{};
        value.id = key;
        value.key = key;
        value.title = title;
        value.category = category;
        value.type = type;
        return value;
    };
    const auto toggle = [&](const char* key, const char* title, const char* category, const char* defaultValue) {
        auto value = node(key, title, category, ConfigControlTypeV2::Toggle);
        value.defaultValue = defaultValue;
        schema.node(std::move(value));
    };
    toggle("m_showFps", "FPS", "information", "true");
    toggle("m_showCoordinates", "Precise Coordinates", "information", "true");
    toggle("m_showBlockCoordinates", "Block Coordinates", "information", "true");
    toggle("m_showChunkCoordinates", "Chunk Coordinates", "information", "true");
    toggle("m_showFacing", "Cardinal Direction", "information", "true");
    toggle("m_showRotation", "Yaw and Pitch", "information", "true");
    toggle("m_showDimension", "Dimension", "information", "true");
    toggle("m_showSpeed", "Movement Speed", "information", "true");
    toggle("m_showTarget", "Crosshair Target", "information", "true");

    toggle("m_background", "Line Backgrounds", "appearance", "true");
    auto opacity = node("m_backgroundOpacity", "Background Opacity", "appearance", ConfigControlTypeV2::SliderFloat);
    opacity.minValue = "0.05";
    opacity.maxValue = "1";
    opacity.step = "0.05";
    opacity.unit = "";
    opacity.defaultValue = "0.44";
    opacity.visibleWhen = {{"m_background", ConfigConditionOpV2::Truthy, {}}};
    schema.node(std::move(opacity));
    auto backgroundColor = node("m_backgroundColor", "Background Color", "appearance", ConfigControlTypeV2::Color);
    backgroundColor.defaultValue = "#505050";
    backgroundColor.colorAlpha = false;
    schema.node(std::move(backgroundColor));
    auto textSize = node("m_textSize", "Text Size", "appearance", ConfigControlTypeV2::SliderFloat);
    textSize.minValue = "8";
    textSize.maxValue = "24";
    textSize.step = "1";
    textSize.unit = " px";
    textSize.defaultValue = "14";
    schema.node(std::move(textSize));
    toggle("m_shadowText", "Text Shadow", "appearance", "true");
    toggle("m_whiteText", "White Text", "appearance", "false");
    toggle("m_spaceModules", "Space Between Sections", "appearance", "true");
    toggle("m_classicColors", "Classic BetterF3 Colors", "appearance", "true");

    auto accent = node("m_accentColor", "Accent / Emphasis Color", "palette", ConfigControlTypeV2::Color);
    accent.defaultValue = "#55D7FF";
    accent.colorAlpha = false;
    schema.node(std::move(accent));
    auto labels = node("m_labelColor", "Label Color", "palette", ConfigControlTypeV2::Color);
    labels.defaultValue = "#AEBECD";
    labels.colorAlpha = false;
    schema.node(std::move(labels));
    auto values = node("m_textColor", "Value Color", "palette", ConfigControlTypeV2::Color);
    values.defaultValue = "#F0F4F8";
    values.colorAlpha = false;
    schema.node(std::move(values));

    const auto slider = [&](const char* key, const char* title, const char* min, const char* max,
                            const char* step, const char* unit = "") {
        auto value = node(key, title, "editor", ConfigControlTypeV2::SliderFloat);
        value.minValue = min;
        value.maxValue = max;
        value.step = step;
        value.unit = unit;
        schema.node(std::move(value));
    };
    slider("m_gridSize", "Snap Grid Size", "1", "100", "1");
    slider("m_gridGap", "Snap Grid Gap", "0", "100", "1");
    slider("m_snapDistance", "Snap Distance", "1", "100", "1", " px");
    toggle("m_snapGrid", "Snap to Grid", "editor", "true");
    toggle("m_snapElements", "Snap to HUD Elements", "editor", "true");
    toggle("m_snapCenter", "Snap to Screen Center", "editor", "true");
    schema.node(node("keybind", "Toggle Keybind", "information", ConfigControlTypeV2::Keybind));

    setConfigSchemaJson(moduleId, schema.toJson());
}

void BetterF3Module::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    std::lock_guard lock(m_mutex);
    const auto readFloat = [&](const char* key, float& target, float minimum, float maximum) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_number()) return;
        const float value = it->get<float>();
        if (std::isfinite(value)) target = std::clamp(value, minimum, maximum);
    };
    const auto readBool = [&](const char* key, bool& target) {
        const auto it = j.find(key);
        if (it != j.end() && it->is_boolean()) target = it->get<bool>();
    };
    const auto readString = [&](const char* key, std::string& target) {
        const auto it = j.find(key);
        if (it != j.end() && it->is_string()) target = it->get<std::string>();
    };

    readFloat(HudPositionX, m_settings.x, 0.0f, 4000.0f);
    readFloat(HudPositionY, m_settings.y, 0.0f, 4000.0f);
    readFloat(HudRightPositionX, m_settings.rightX, -1.0f, 4000.0f);
    readFloat(HudRightPositionY, m_settings.rightY, -1.0f, 4000.0f);
    readFloat("m_textSize", m_settings.textSize, 8.0f, 24.0f);
    readFloat("m_backgroundOpacity", m_settings.backgroundOpacity, 0.05f, 1.0f);
    readFloat("m_gridSize", m_settings.gridSize, 1.0f, 100.0f);
    readFloat("m_gridGap", m_settings.gridGap, 0.0f, 100.0f);
    readFloat("m_snapDistance", m_settings.snapDistance, 1.0f, 100.0f);
    readBool("m_showFps", m_settings.showFps);
    readBool("m_showCoordinates", m_settings.showCoordinates);
    readBool("m_showBlockCoordinates", m_settings.showBlockCoordinates);
    readBool("m_showChunkCoordinates", m_settings.showChunkCoordinates);
    readBool("m_showFacing", m_settings.showFacing);
    readBool("m_showRotation", m_settings.showRotation);
    readBool("m_showDimension", m_settings.showDimension);
    readBool("m_showSpeed", m_settings.showSpeed);
    readBool("m_showTarget", m_settings.showTarget);
    readBool("m_background", m_settings.background);
    readBool("m_shadowText", m_settings.shadowText);
    readBool("m_whiteText", m_settings.whiteText);
    readBool("m_spaceModules", m_settings.spaceModules);
    readBool("m_classicColors", m_settings.classicColors);
    readBool("m_snapGrid", m_settings.snapGrid);
    readBool("m_snapElements", m_settings.snapElements);
    readBool("m_snapCenter", m_settings.snapCenter);
    readString("m_backgroundColor", m_settings.backgroundColor);
    readString("m_accentColor", m_settings.accentColor);
    readString("m_textColor", m_settings.textColor);
    readString("m_labelColor", m_settings.labelColor);

    // The pre-restyle defaults were 12 px text and 0.62 background opacity.
    // Move those untouched defaults to the BetterF3-like defaults once, while
    // preserving values the user had deliberately changed.
    if (!j.contains(HudStyleVersion)) {
        const auto hadLegacyDefault = [&](const char* key, float value) {
            const auto it = j.find(key);
            return it != j.end() && it->is_number() &&
                   std::abs(it->get<float>() - value) < 0.001f;
        };
        if (hadLegacyDefault("m_textSize", 12.0f)) m_settings.textSize = 14.0f;
        if (hadLegacyDefault("m_backgroundOpacity", 0.62f)) {
            m_settings.backgroundOpacity = betterf3::data::DefaultBackgroundOpacity;
        }
    }
}

void BetterF3Module::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    std::lock_guard lock(m_mutex);
    j[HudPositionX] = m_settings.x;
    j[HudPositionY] = m_settings.y;
    j[HudRightPositionX] = m_settings.rightX;
    j[HudRightPositionY] = m_settings.rightY;
    j[HudStyleVersion] = 2;
    j["m_textSize"] = m_settings.textSize;
    j["m_backgroundOpacity"] = m_settings.backgroundOpacity;
    j["m_gridSize"] = m_settings.gridSize;
    j["m_gridGap"] = m_settings.gridGap;
    j["m_snapDistance"] = m_settings.snapDistance;
    j["m_showFps"] = m_settings.showFps;
    j["m_showCoordinates"] = m_settings.showCoordinates;
    j["m_showBlockCoordinates"] = m_settings.showBlockCoordinates;
    j["m_showChunkCoordinates"] = m_settings.showChunkCoordinates;
    j["m_showFacing"] = m_settings.showFacing;
    j["m_showRotation"] = m_settings.showRotation;
    j["m_showDimension"] = m_settings.showDimension;
    j["m_showSpeed"] = m_settings.showSpeed;
    j["m_showTarget"] = m_settings.showTarget;
    j["m_background"] = m_settings.background;
    j["m_shadowText"] = m_settings.shadowText;
    j["m_whiteText"] = m_settings.whiteText;
    j["m_spaceModules"] = m_settings.spaceModules;
    j["m_classicColors"] = m_settings.classicColors;
    j["m_snapGrid"] = m_settings.snapGrid;
    j["m_snapElements"] = m_settings.snapElements;
    j["m_snapCenter"] = m_settings.snapCenter;
    j["m_backgroundColor"] = m_settings.backgroundColor;
    j["m_accentColor"] = m_settings.accentColor;
    j["m_textColor"] = m_settings.textColor;
    j["m_labelColor"] = m_settings.labelColor;
}
