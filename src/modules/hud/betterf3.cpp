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
constexpr char HudElementId[] = "bettertools.betterf3.panel";
constexpr float PanelPadding = 7.0f;
constexpr float AccentWidth = 3.0f;
constexpr float RowGap = 3.0f;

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
    const auto alpha = static_cast<std::uint32_t>(std::clamp(opacity, 0.0f, 1.0f) * 255.0f);
    return (alpha << 24) | (color & 0x00FFFFFFu);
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
             float x, float baseline, float size, std::uint32_t color,
             std::string text) {
    pl::modmenu::DrawCommand command{};
    command.type = pl::modmenu::DrawCommandType::Text;
    command.x = x;
    command.y = baseline;
    command.w = 0.0f;
    command.size = size;
    command.color = color;
    command.text = std::move(text);
    commands.push_back(std::move(command));
}

} // namespace

BetterF3Module::BetterF3Module()
    : Module("BetterF3", "A configurable Bedrock debug HUD with live performance, coordinates, direction, and world details.") {}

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

void BetterF3Module::submitEditor(float width, float height, const Settings& config) const {
    pl::modmenu::HudEditorElement element{};
    element.elementId = HudElementId;
    element.displayName = name;
    element.positionKeyX = HudPositionX;
    element.positionKeyY = HudPositionY;
    element.x = config.x;
    element.y = config.y;
    element.width = std::max(1.0f, width);
    element.height = std::max(1.0f, height);
    element.gridSize = config.gridSize;
    element.gridGap = config.gridGap;
    element.snapThreshold = config.snapDistance;
    element.snapFlags =
        (config.snapGrid ? pl::modmenu::HudSnapGrid : pl::modmenu::HudSnapNone) |
        (config.snapElements ? pl::modmenu::HudSnapElements : pl::modmenu::HudSnapNone) |
        (config.snapCenter ? pl::modmenu::HudSnapScreenCenter : pl::modmenu::HudSnapNone);
    pl::modmenu::submitHudEditorElements(moduleId, std::span(&element, 1));
}

void BetterF3Module::onFrame() {
    const Settings config = settings();
    const auto now = std::chrono::steady_clock::now();
    updateFps(now);

    auto* client = static_cast<bettertools::sdk::ClientInstance*>(
        bettertools::core::gamehooks::clientInstance());
    auto* player = usablePointer(client) && getLocalPlayer ? getLocalPlayer(client) : nullptr;
    if (!usablePointer(player) || !usablePointer(player->stateVectorComponent())) {
        m_lastLevel = nullptr;
        m_hasSpeedSample = false;
        m_speed = 0.0f;
        pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});
        submitEditor(176.0f, config.textSize + PanelPadding * 2.0f, config);
        return;
    }

    const bettertools::sdk::Vec3 position = player->position();
    if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) {
        m_lastLevel = nullptr;
        m_hasSpeedSample = false;
        m_speed = 0.0f;
        pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});
        submitEditor(176.0f, config.textSize + PanelPadding * 2.0f, config);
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

    std::vector<BetterF3Module::Row> rows;
    rows.reserve(9);
    if (config.showFps) rows.emplace_back("FPS", std::to_string(m_fps));
    if (config.showCoordinates) {
        rows.emplace_back("XYZ", betterf3::data::formatCoordinates(position.x, position.y, position.z));
    }
    if (config.showBlockCoordinates && block) {
        rows.emplace_back("Block", std::to_string(block->x) + ", " + std::to_string(block->y) + ", " + std::to_string(block->z));
    }
    if (config.showChunkCoordinates && block) {
        rows.emplace_back("Chunk", std::to_string(betterf3::data::chunkCoordinate(block->x)) + ", " +
                                   std::to_string(betterf3::data::chunkCoordinate(block->z)));
    }
    if (config.showFacing && hasRotation) {
        rows.emplace_back("Facing", betterf3::data::facing(rotation.y));
    }
    if (config.showRotation && hasRotation) {
        rows.emplace_back("Rotation", betterf3::data::formatRotation(rotation.y, rotation.x));
    }
    if (config.showDimension) rows.emplace_back("Dimension", dimensionLabel(dimensionId));
    if (config.showSpeed) rows.emplace_back("Speed", formatSpeed(m_speed));
    if (config.showTarget) {
        std::string target = "None";
        auto* levelObject = player->level();
        auto* hit = usablePointer(levelObject) ? levelObject->storedHitResult() : nullptr;
        if (usablePointer(hit)) {
            if (hit->type() == 0) {
                const auto targetBlock = hit->blockPosition();
                target = "Block " + std::to_string(targetBlock.x) + ", " +
                         std::to_string(targetBlock.y) + ", " + std::to_string(targetBlock.z);
            } else if (hit->type() == 1) {
                target = "Entity";
            }
        }
        rows.emplace_back("Target", std::move(target));
    }

    const float textSize = std::clamp(config.textSize, 8.0f, 24.0f);
    const float lineHeight = textSize + RowGap;
    const float contentX = config.x + PanelPadding + AccentWidth + 3.0f;
    const float labelGap = std::max(6.0f, textSize * 0.45f);
    const auto accentColor = parseColor(config.accentColor, 0xFF55D7FFu);
    const auto textColor = parseColor(config.textColor, 0xFFF0F4F8u);
    const auto labelColor = parseColor(config.labelColor, 0xFFAEBECDu);

    float contentWidth = betterf3::data::approximateTextWidth("BETTERF3", textSize);
    for (const auto& [label, value] : rows) {
        const float rowWidth = betterf3::data::approximateTextWidth(label, textSize) + labelGap +
                               betterf3::data::approximateTextWidth(value, textSize);
        contentWidth = std::max(contentWidth, rowWidth);
    }
    const float panelWidth = PanelPadding * 2.0f + AccentWidth + 3.0f + contentWidth;
    const float titleBaseline = config.y + PanelPadding + textSize;
    const float dividerY = config.y + PanelPadding + lineHeight + 1.0f;
    const float rowTop = dividerY + 4.0f;
    const float panelHeight = (rowTop - config.y) + rows.size() * lineHeight + PanelPadding;

    std::vector<pl::modmenu::DrawCommand> commands;
    commands.reserve(4 + rows.size() * 2);
    if (config.background) {
        addRectangle(commands, config.x, config.y, panelWidth, panelHeight,
                     withOpacity(0xFF101820u, config.backgroundOpacity));
    }
    addRectangle(commands, config.x, config.y, AccentWidth, panelHeight,
                 withOpacity(accentColor, config.background ? 1.0f : 0.9f));
    addText(commands, contentX, titleBaseline, textSize, accentColor, "BETTERF3");
    addRectangle(commands, contentX, dividerY, std::max(1.0f, contentWidth), 1.0f,
                 withOpacity(accentColor, 0.42f));

    float baseline = rowTop + textSize;
    for (const auto& [label, value] : rows) {
        addText(commands, contentX, baseline, textSize, labelColor, label);
        const float valueX = contentX + betterf3::data::approximateTextWidth(label, textSize) + labelGap;
        addText(commands, valueX, baseline, textSize, textColor, value);
        baseline += lineHeight;
    }

    pl::modmenu::submitDrawCommands(moduleId, commands);
    submitEditor(panelWidth, panelHeight, config);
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
        .category("appearance", "Appearance", "Style the debug panel")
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
    const auto toggle = [&](const char* key, const char* title) {
        auto value = node(key, title, "information", ConfigControlTypeV2::Toggle);
        value.defaultValue = "true";
        schema.node(std::move(value));
    };
    toggle("m_showFps", "FPS");
    toggle("m_showCoordinates", "Precise Coordinates");
    toggle("m_showBlockCoordinates", "Block Coordinates");
    toggle("m_showChunkCoordinates", "Chunk Coordinates");
    toggle("m_showFacing", "Cardinal Direction");
    toggle("m_showRotation", "Yaw and Pitch");
    toggle("m_showDimension", "Dimension");
    toggle("m_showSpeed", "Movement Speed");
    toggle("m_showTarget", "Crosshair Target");

    auto background = node("m_background", "Panel Background", "appearance", ConfigControlTypeV2::Toggle);
    background.defaultValue = "true";
    schema.node(std::move(background));
    auto opacity = node("m_backgroundOpacity", "Background Opacity", "appearance", ConfigControlTypeV2::SliderFloat);
    opacity.minValue = "0.05";
    opacity.maxValue = "1";
    opacity.step = "0.05";
    opacity.unit = "";
    opacity.defaultValue = "0.62";
    opacity.visibleWhen = {{"m_background", ConfigConditionOpV2::Truthy, {}}};
    schema.node(std::move(opacity));
    auto textSize = node("m_textSize", "Text Size", "appearance", ConfigControlTypeV2::SliderFloat);
    textSize.minValue = "8";
    textSize.maxValue = "24";
    textSize.step = "1";
    textSize.unit = " px";
    textSize.defaultValue = "12";
    schema.node(std::move(textSize));
    auto accent = node("m_accentColor", "Accent Color", "appearance", ConfigControlTypeV2::Color);
    accent.defaultValue = "#55D7FF";
    accent.colorAlpha = false;
    schema.node(std::move(accent));
    auto labels = node("m_labelColor", "Label Color", "appearance", ConfigControlTypeV2::Color);
    labels.defaultValue = "#AEBECD";
    labels.colorAlpha = false;
    schema.node(std::move(labels));
    auto values = node("m_textColor", "Value Color", "appearance", ConfigControlTypeV2::Color);
    values.defaultValue = "#F0F4F8";
    values.colorAlpha = false;
    schema.node(std::move(values));

    auto slider = [&](const char* key, const char* title, const char* min, const char* max,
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
    auto snapGrid = node("m_snapGrid", "Snap to Grid", "editor", ConfigControlTypeV2::Toggle);
    snapGrid.defaultValue = "true";
    schema.node(std::move(snapGrid));
    auto snapElements = node("m_snapElements", "Snap to HUD Elements", "editor", ConfigControlTypeV2::Toggle);
    snapElements.defaultValue = "true";
    schema.node(std::move(snapElements));
    auto snapCenter = node("m_snapCenter", "Snap to Screen Center", "editor", ConfigControlTypeV2::Toggle);
    snapCenter.defaultValue = "true";
    schema.node(std::move(snapCenter));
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
    readBool("m_snapGrid", m_settings.snapGrid);
    readBool("m_snapElements", m_settings.snapElements);
    readBool("m_snapCenter", m_settings.snapCenter);
    readString("m_accentColor", m_settings.accentColor);
    readString("m_textColor", m_settings.textColor);
    readString("m_labelColor", m_settings.labelColor);
}

void BetterF3Module::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    std::lock_guard lock(m_mutex);
    j[HudPositionX] = m_settings.x;
    j[HudPositionY] = m_settings.y;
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
    j["m_snapGrid"] = m_settings.snapGrid;
    j["m_snapElements"] = m_settings.snapElements;
    j["m_snapCenter"] = m_settings.snapCenter;
    j["m_accentColor"] = m_settings.accentColor;
    j["m_textColor"] = m_settings.textColor;
    j["m_labelColor"] = m_settings.labelColor;
}
