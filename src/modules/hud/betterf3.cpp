#include "betterf3.hpp"
#include "betterf3_data.hpp"
#include "betterf3_telemetry.hpp"

#include "core/GameHooks.hpp"
#include "config/ConfigManager.hpp"
#include "../misc/overlay_button_style.hpp"
#include <bettertools/Version.hpp>
#include <bettertools/events/EventBus.hpp>
#include <bettertools/events/LocalPlayerTickEvent.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <bettertools/sdk/render/Block.hpp>
#include <bettertools/sdk/SafeRead.hpp>
#include <bettertools/sdk/world/Actor.hpp>
#include <bettertools/sdk/world/BlockSource.hpp>
#include <bettertools/sdk/world/Dimension.hpp>
#include <bettertools/sdk/world/HitResult.hpp>
#include <bettertools/sdk/world/Level.hpp>
#include "sdk/world/NearbyActors.hpp"
#include <bettertools/sdk/world/Weather.hpp>
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(__ANDROID__)
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#endif

namespace {

constexpr char HudPositionX[] = "hudPosX";
constexpr char HudPositionY[] = "hudPosY";
constexpr char HudRightPositionX[] = "hudPosRightX";
constexpr char HudRightPositionY[] = "hudPosRightY";
constexpr char HudStyleVersion[] = "m_betterF3StyleVersion";
constexpr char HudElementId[] = "bettertools.betterf3.panel";
constexpr char HudTargetElementId[] = "bettertools.betterf3.target";
constexpr char F3ButtonId[] = "bettertools.BetterF3.F3";
constexpr int AndroidKeyCodeF3 = 133;
constexpr float SpacerScale = 0.55f;
constexpr float FallbackSurfaceWidth = 1920.0f;

constexpr char F3ButtonSvg[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 54 54">
    <rect x="1" y="1" width="52" height="52" rx="4" fill="#262626" fill-opacity="0.82" stroke="#8A8A8A" stroke-width="2"/>
    <rect x="4" y="4" width="46" height="46" rx="2" fill="none" stroke="#4A4A4A" stroke-width="1.5"/>
</svg>)svg";

constexpr char F3ButtonActiveSvg[] = R"svg(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 54 54">
    <rect x="1" y="1" width="52" height="52" rx="4" fill="#1B3B24" fill-opacity="0.88" stroke="#55FF55" stroke-width="2"/>
    <rect x="4" y="4" width="46" height="46" rx="2" fill="none" stroke="#2D7A3E" stroke-width="1.5"/>
</svg>)svg";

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
using SdkClient = bettertools::sdk::ClientInstance;
using SdkPlayer = bettertools::sdk::Player;
using SdkBlockSource = bettertools::sdk::BlockSource;
using SdkBlock = bettertools::sdk::Block;
using SdkBlockPos = bettertools::sdk::BlockPos;
using GetLocalPlayerFn = SdkPlayer* (*)(SdkClient*);
using GetDimensionIdFn = int (*)(SdkBlockSource*);
using GetBlockFn = const SdkBlock* (*)(SdkBlockSource*, const SdkBlockPos&);
using GetBrightnessFn = float (*)(SdkBlockSource*, const SdkBlockPos&);
using IsSolidBlockFn = bool (*)(SdkBlockSource*, const SdkBlockPos&);
using GetWorldTimeFn = std::int32_t (*)(void*);
using HitResultGetEntityFn = void* (*)(const void*);
GetLocalPlayerFn getLocalPlayer = nullptr;
GetDimensionIdFn getDimensionId = nullptr;
GetBlockFn getBlock = nullptr;
GetBrightnessFn getBrightness = nullptr;
IsSolidBlockFn isSolidBlock = nullptr;
GetWorldTimeFn getWorldTime = nullptr;
HitResultGetEntityFn getHitEntity = nullptr;

bool usablePointer(const void* pointer) {
    constexpr std::uintptr_t AddressMask = 0x00FFFFFFFFFFFFFFULL;
    constexpr std::uintptr_t MinimumAddress = 0x10000ULL;
    constexpr std::uintptr_t MaximumAddress = 0x0001000000000000ULL;
    const auto address = reinterpret_cast<std::uintptr_t>(pointer) & AddressMask;
    return address >= MinimumAddress && address < MaximumAddress;
}

void resolveGameFunctions() {
    using bettertools::memory::SignatureId;
    if (!getLocalPlayer) getLocalPlayer = reinterpret_cast<GetLocalPlayerFn>(
        bettertools::memory::resolve(SignatureId::ClientInstanceGetLocalPlayer));
    if (!getDimensionId) getDimensionId = reinterpret_cast<GetDimensionIdFn>(
        bettertools::memory::resolve(SignatureId::BlockSourceGetDimensionId));
    if (!getBlock) getBlock = reinterpret_cast<GetBlockFn>(
        bettertools::memory::resolve(SignatureId::BlockSourceGetBlock));
    if (!getBrightness) getBrightness = reinterpret_cast<GetBrightnessFn>(
        bettertools::memory::resolve(SignatureId::BlockSourceGetBrightness));
    if (!isSolidBlock) isSolidBlock = reinterpret_cast<IsSolidBlockFn>(
        bettertools::memory::resolve(SignatureId::BlockSourceIsSolidBlockingBlock));
    if (!getWorldTime) getWorldTime = reinterpret_cast<GetWorldTimeFn>(
        bettertools::memory::resolve(SignatureId::Time));
    if (!getHitEntity) getHitEntity = reinterpret_cast<HitResultGetEntityFn>(
        bettertools::memory::resolve(SignatureId::HitResultGetEntity));
}

bool finiteVector(const bettertools::sdk::Vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool safePlayerBounds(SdkPlayer* player, bettertools::sdk::AABB& bounds) {
    using namespace bettertools::sdk;
    constexpr std::size_t componentOffset = offsets::Actor::mStateVectorComponent +
                                            offsets::BuiltInActorComponents::mAABBShapeComponent;
    std::uintptr_t componentFieldAddress{};
    if (!checkedAddress(player, componentOffset, componentFieldAddress)) return false;

    void* component{};
    if (!safeReadValue(reinterpret_cast<const void*>(componentFieldAddress), component) ||
        !usablePointer(component)) return false;

    std::uintptr_t boundsAddress{};
    if (!checkedAddress(component, offsets::AABBShapeComponent::mAABB, boundsAddress)) return false;
    return safeReadValue(reinterpret_cast<const void*>(boundsAddress), bounds);
}

bool playerWorldPosition(SdkPlayer* player, bettertools::sdk::Vec3& position) {
    if (!usablePointer(player) || !usablePointer(player->stateVectorComponent())) return false;

    const auto nativePosition = player->position();
    bettertools::sdk::AABB bounds{};
    safePlayerBounds(player, bounds);

    // Bedrock's actor origin may sit above the feet, while the game's Position
    // and Block coordinates are feet-based. Prefer native X/Z, but take Y from
    // the world-space AABB's minimum when valid.
    const auto resolvedPosition = betterf3::data::resolvePlayerWorldPosition(
        {nativePosition.x, nativePosition.y, nativePosition.z},
        {bounds.min.x, bounds.min.y, bounds.min.z},
        {bounds.max.x, bounds.max.y, bounds.max.z});
    if (!resolvedPosition) return false;
    position = {resolvedPosition->x, resolvedPosition->y, resolvedPosition->z};
    return true;
}

std::string compactText(std::string value, std::size_t maxCharacters) {
    if (value.size() > maxCharacters) {
        value.resize(maxCharacters > 3 ? maxCharacters - 3 : maxCharacters);
        if (maxCharacters > 3) value += "...";
    }
    return value;
}

std::string formatMemoryUsage(const betterf3::telemetry::MemorySnapshot& memory) {
    if (memory.totalKb == 0) return "Unavailable";
    const auto usedKb = memory.usedKb();
    const auto percent = static_cast<int>(std::lround(
        100.0 * static_cast<double>(usedKb) / static_cast<double>(memory.totalKb)));
    char text[80];
    std::snprintf(text, sizeof(text), "%d%%  %llu/%llu MB", percent,
                  static_cast<unsigned long long>(usedKb / 1024),
                  static_cast<unsigned long long>(memory.totalKb / 1024));
    return text;
}

std::string formatProcessMemory(std::uint64_t rssKb) {
    if (rssKb == 0) return "Unavailable";
    char text[64];
    std::snprintf(text, sizeof(text), "%llu MB RSS",
                  static_cast<unsigned long long>(rssKb / 1024));
    return text;
}

std::string localClock() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[32];
    std::snprintf(text, sizeof(text), "%02d:%02d:%02d",
                  local.tm_hour, local.tm_min, local.tm_sec);
    return text;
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

std::uint32_t multiplyAlpha(std::uint32_t color, float multiplier) {
    const float factor = std::isfinite(multiplier) ? std::clamp(multiplier, 0.0f, 1.0f) : 0.0f;
    const auto alpha = static_cast<std::uint32_t>(std::lround(
        static_cast<float>((color >> 24) & 0xFFu) * factor));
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
        case 0: return "minecraft:overworld";
        case 1: return "minecraft:the_nether";
        case 2: return "minecraft:the_end";
        default: return "minecraft:custom_" + std::to_string(dimensionId);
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
    : Module("BetterF3", "A color-coded F3-style Bedrock HUD with live world, target, graphics, and system telemetry.") {}

BetterF3Module::~BetterF3Module() {
    pl::modmenu::unregisterButton(F3ButtonId);
}

void BetterF3Module::onInit() {
    resolveGameFunctions();
    bettertools::sdk::NearbyActors::initialize();
    bettertools::events::bus().subscribe<bettertools::events::LocalPlayerTickEvent>(
        [this](const bettertools::events::LocalPlayerTickEvent& event) {
            updateWorldTelemetry(event.player, std::chrono::steady_clock::now());
        });
}

void BetterF3Module::onEnable() {
    setOverlayOpen(true);
    m_resetAnimator.store(true, std::memory_order_relaxed);
}

bool BetterF3Module::onKeyEvent(int keyCode, bool isDown) {
    if (!isDown || keyCode != AndroidKeyCodeF3 || !enabled) return false;
    toggleOverlay();
    return true;
}

void BetterF3Module::toggleOverlay() noexcept {
    const bool open = m_overlayOpen.load(std::memory_order_relaxed);
    m_overlayOpen.store(!open, std::memory_order_relaxed);
}

void BetterF3Module::setOverlayOpen(bool open) noexcept {
    m_overlayOpen.store(open, std::memory_order_relaxed);
}

void BetterF3Module::onF3ButtonClick() {
    if (!enabled) {
        setMasterEnabled(true);
        if (!keybindActive) setKeybindActive(true);
        updateEnabledState();
        if (!enabled) return;
        setOverlayOpen(true);
        bettertools::config::ConfigManager::get().save();
        return;
    }
    toggleOverlay();
}

void BetterF3Module::registerOverlayButton() {
    pl::modmenu::unregisterButton(F3ButtonId);
    if (moduleId.empty() || !settings().showF3Bottom) return;

    const std::string inactiveSvg = overlaystyle::opacitySvg(F3ButtonSvg, 0.90f);
    const std::string activeSvg = overlaystyle::opacitySvg(F3ButtonActiveSvg, 0.92f);
    pl::modmenu::ButtonBuilder builder(F3ButtonId, "F3");
    builder.moduleId(moduleId)
        .label("F3")
        .behavior(pl::modmenu::ButtonBehavior::Click)
        .defaultVisible(true)
        .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
        .styleColors(0x00000001u, 0x00000001u, 0x00000001u)
        .svgIcon(inactiveSvg, false)
        .activeSvgIcon(activeSvg)
        .textColor(0xFFFFFFFFu)
        .activeTextColor(0xFF55FF55u)
        .sizeScale(0.95f, 0.95f)
        .onEvent([this](std::string_view, pl::modmenu::ButtonEvent event, float) {
            if (event == pl::modmenu::ButtonEvent::Click) onF3ButtonClick();
        });
    (void)builder.registerButton();
}

void BetterF3Module::clearOverlay() {
    if (!m_overlaySubmitted.exchange(false, std::memory_order_relaxed)) return;
    pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});
    pl::modmenu::submitHudEditorElements(moduleId,
        std::span<const pl::modmenu::HudEditorElement>{});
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

void BetterF3Module::updateWorldTelemetry(void* rawPlayer, std::chrono::steady_clock::time_point now) {
    std::lock_guard worldUpdateLock(m_worldUpdateMutex);
    WorldTelemetry sample{};
    if (!enabled || !usablePointer(rawPlayer)) {
        m_lastLevel = nullptr;
        m_hasSpeedSample = false;
        m_speed = 0.0f;
        m_highestBlockScanner.reset();
        m_lastEntityScan = {};
        m_entityTotal = 0;
        m_entityPlayers = 0;
        m_entityMobs = 0;
        std::lock_guard lock(m_telemetryMutex);
        m_previousPlayerTick = {};
        m_playerTickMs = 0.0f;
        m_worldTelemetry = std::move(sample);
        return;
    }

    auto* player = static_cast<SdkPlayer*>(rawPlayer);
    if (!playerWorldPosition(player, sample.position)) {
        m_lastLevel = nullptr;
        m_hasSpeedSample = false;
        m_speed = 0.0f;
        m_highestBlockScanner.reset();
        m_lastEntityScan = {};
        m_entityTotal = 0;
        m_entityPlayers = 0;
        m_entityMobs = 0;
        std::lock_guard lock(m_telemetryMutex);
        m_previousPlayerTick = now;
        m_playerTickMs = 0.0f;
        m_worldTelemetry = std::move(sample);
        return;
    }

    {
        std::lock_guard lock(m_telemetryMutex);
        if (m_previousPlayerTick.time_since_epoch().count() != 0 && now >= m_previousPlayerTick) {
            const float elapsed = std::chrono::duration<float, std::milli>(now - m_previousPlayerTick).count();
            m_playerTickMs = std::isfinite(elapsed) && elapsed >= 1.0f && elapsed < 1000.0f
                ? elapsed : 0.0f;
        } else {
            m_playerTickMs = 0.0f;
        }
        m_previousPlayerTick = now;
    }

    sample.hasPlayer = true;
    auto* level = player->level();
    updateSpeed(usablePointer(level) ? level : nullptr, sample.position, now);
    sample.speed = m_speed;

    if (usablePointer(player->rotationComponent())) {
        sample.rotation = player->rotation();
        sample.hasRotation = std::isfinite(sample.rotation.x) && std::isfinite(sample.rotation.y);
    }

    auto* dimension = player->dimension();
    auto* blockSource = usablePointer(dimension) ? dimension->blockSource() : nullptr;
    auto* client = static_cast<SdkClient*>(bettertools::core::gamehooks::clientInstance());
    if (!usablePointer(blockSource) && usablePointer(client)) blockSource = client->region();
    const bool hasBlockSource = usablePointer(blockSource);

    if (const auto block = betterf3::data::blockPosition(
            sample.position.x, sample.position.y, sample.position.z)) {
        sample.hasBlock = true;
        sample.block = *block;
        if (const auto chunk = betterf3::data::chunkCoordinates(*block)) {
            sample.hasChunk = true;
            sample.chunk = *chunk;
        }
    }

    if (hasBlockSource && getDimensionId) {
        const int id = getDimensionId(blockSource);
        if (id >= -1 && id <= 16) sample.dimensionId = id;
    }

    const Settings config = settings();
    if (config.showLighting && hasBlockSource && sample.hasBlock && getBrightness) {
        const float brightness = getBrightness(blockSource,
            SdkBlockPos{sample.block.x, sample.block.y, sample.block.z});
        if (std::isfinite(brightness) && brightness >= 0.0f && brightness <= 1.25f) {
            sample.hasBrightness = true;
            sample.lightLevel = betterf3::data::brightnessToLightLevel(brightness, sample.dimensionId);
        }
    }

    if (config.showWorldTime && usablePointer(level) && getWorldTime) {
        sample.worldTicks = getWorldTime(level);
        sample.hasWorldTime = sample.worldTicks >= 0;
    }

    if (config.showWeather && usablePointer(dimension)) {
        auto* weather = dimension->weather();
        if (usablePointer(weather)) {
            sample.rainLevel = weather->rainLevel();
            sample.lightningLevel = weather->lightningLevel();
            sample.hasWeather = std::isfinite(sample.rainLevel) && std::isfinite(sample.lightningLevel) &&
                                sample.rainLevel >= 0.0f && sample.rainLevel <= 1.0f &&
                                sample.lightningLevel >= 0.0f && sample.lightningLevel <= 1.0f;
        }
    }

    if (config.showHighestBlock && hasBlockSource && sample.hasBlock && isSolidBlock) {
        const int minY = blockSource->minHeight();
        const int maxY = blockSource->maxHeight() + 1;
        if (maxY > minY && maxY - minY <= 4096) {
            const betterf3::data::HighestBlockScanner::Column column{
                player, blockSource, sample.dimensionId, sample.block.x, sample.block.z, minY, maxY};
            const auto highest = m_highestBlockScanner.update(column, now,
                [blockSource](int x, int y, int z) {
                    return isSolidBlock(blockSource, SdkBlockPos{x, y, z});
                });
            sample.hasHighestBlockQuery = true;
            sample.hasHighestBlock = highest.hasHighest;
            sample.highestBlockScanning = highest.scanning;
            sample.highestBlockY = highest.y;
        } else {
            m_highestBlockScanner.reset();
        }
    } else {
        m_highestBlockScanner.reset();
    }

    if (config.showNearbyEntities) {
        const bool firstScan = m_lastEntityScan.time_since_epoch().count() == 0;
        if (firstScan || now < m_lastEntityScan || now - m_lastEntityScan >= std::chrono::milliseconds(500)) {
            m_lastEntityScan = now;
            m_entityTotal = 0;
            m_entityPlayers = 0;
            m_entityMobs = 0;
            const bettertools::sdk::NearbyActors nearby{player, {64.0f, 64.0f, 64.0f}, 1};
            for (const auto& entry : nearby.entries()) {
                if (!usablePointer(entry.actor)) continue;
                ++m_entityTotal;
                const auto categories = entry.actor->categories();
                if ((categories & bettertools::sdk::offsets::ActorCategories::IsPlayer) != 0) {
                    ++m_entityPlayers;
                } else if ((categories & bettertools::sdk::offsets::ActorCategories::IsMob) != 0) {
                    ++m_entityMobs;
                }
            }
        }
        sample.hasEntities = true;
        sample.entityTotal = m_entityTotal;
        sample.entityPlayers = m_entityPlayers;
        sample.entityMobs = m_entityMobs;
    }

    if (config.showTarget && usablePointer(level)) {
        const auto* hit = level->storedHitResult();
        if (usablePointer(hit)) {
            const auto hitPosition = hit->position();
            if (finiteVector(hitPosition)) {
                const float dx = hitPosition.x - sample.position.x;
                const float dy = hitPosition.y - sample.position.y;
                const float dz = hitPosition.z - sample.position.z;
                const float distance = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (std::isfinite(distance)) {
                    sample.hasTargetDistance = true;
                    sample.targetDistance = distance;
                }
            }

            if (hit->type() == 0) {
                sample.targetType = 0;
                sample.targetBlock = hit->blockPosition();
                sample.targetBlockFace = hit->facing();
                if (hasBlockSource && getBlock) {
                    const auto* blockInfo = getBlock(blockSource, sample.targetBlock);
                    if (usablePointer(blockInfo)) {
                        const auto name = blockInfo->fullNameView();
                        if (!name.empty()) sample.targetBlockId = compactText(std::string(name), 72);
                        sample.targetLightEmission = blockInfo->lightEmission();
                    }
                }
            } else if (hit->type() == 1) {
                sample.targetType = 1;
                sample.targetEntityType = "Entity";
                void* target = getHitEntity ? getHitEntity(hit) : nullptr;
                if (usablePointer(target)) {
                    const auto categories = reinterpret_cast<bettertools::sdk::Actor*>(target)->categories();
                    if ((categories & bettertools::sdk::offsets::ActorCategories::IsPlayer) != 0) {
                        sample.targetEntityType = "Player";
                    } else if ((categories & bettertools::sdk::offsets::ActorCategories::IsMob) != 0) {
                        sample.targetEntityType = "Mob";
                    }
                }
            }
        }
    }

    std::lock_guard lock(m_telemetryMutex);
    m_worldTelemetry = std::move(sample);
}

void BetterF3Module::updateSystemTelemetry(std::chrono::steady_clock::time_point now) {
    if (m_lastSystemSample.time_since_epoch().count() != 0 &&
        (now < m_lastSystemSample || now - m_lastSystemSample < std::chrono::seconds(1))) return;
    m_lastSystemSample = now;
    auto sample = betterf3::telemetry::collectSystemSnapshot();
    std::lock_guard lock(m_telemetryMutex);
    m_systemTelemetry = std::move(sample);
}

void BetterF3Module::updateRendererTelemetry(std::chrono::steady_clock::time_point now) {
    if (m_lastRendererSample.time_since_epoch().count() != 0 &&
        (now < m_lastRendererSample || now - m_lastRendererSample < std::chrono::milliseconds(500))) return;
    m_lastRendererSample = now;
#if defined(__ANDROID__)
    if (eglGetCurrentContext() == EGL_NO_CONTEXT) return;
    GLint viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    const auto* vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    std::lock_guard lock(m_telemetryMutex);
    if (vendor && vendor[0] != '\0') m_rendererTelemetry.vendor = vendor;
    if (renderer && renderer[0] != '\0') m_rendererTelemetry.renderer = renderer;
    if (version && version[0] != '\0') m_rendererTelemetry.version = version;
    if (viewport[2] > 0 && viewport[3] > 0) {
        m_rendererTelemetry.displayWidth = viewport[2];
        m_rendererTelemetry.displayHeight = viewport[3];
    }
#endif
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
        fillElement(elements[1], HudTargetElementId, "BetterF3 Right Column",
                    HudRightPositionX, HudRightPositionY, rightX, rightY, rightWidth, rightHeight);
        count = 2;
    }
    pl::modmenu::submitHudEditorElements(moduleId, std::span(elements.data(), count));
}

void BetterF3Module::onFrame() {
    const Settings config = settings();
    const auto now = std::chrono::steady_clock::now();
    const bool resetAnimation = m_resetAnimator.exchange(false, std::memory_order_relaxed);
    if (resetAnimation) {
        m_overlayAnimator.reset();
        m_lastFrameTime = now;
    }
    float frameSeconds = 0.0166f;
    if (!resetAnimation && m_lastFrameTime.time_since_epoch().count() != 0 && now >= m_lastFrameTime) {
        frameSeconds = std::chrono::duration<float>(now - m_lastFrameTime).count();
    }
    m_lastFrameTime = now;
    const float animationProgress = m_overlayAnimator.update(
        m_overlayOpen.load(std::memory_order_relaxed), frameSeconds);
    if (!m_overlayAnimator.visible()) {
        clearOverlay();
        return;
    }

    updateFps(now);
    updateSystemTelemetry(now);
    updateRendererTelemetry(now);

    WorldTelemetry world;
    betterf3::telemetry::SystemSnapshot system;
    betterf3::telemetry::RendererSnapshot renderer;
    float playerTickMs = 0.0f;
    {
        std::lock_guard lock(m_telemetryMutex);
        world = m_worldTelemetry;
        system = m_systemTelemetry;
        renderer = m_rendererTelemetry;
        if (m_previousPlayerTick.time_since_epoch().count() != 0 &&
            now >= m_previousPlayerTick && now - m_previousPlayerTick < std::chrono::seconds(2)) {
            playerTickMs = m_playerTickMs;
        }
    }

    const auto surface = pl::modmenu::getHudSurfaceSize();
    const float surfaceWidth = surface.width > 16.0f && std::isfinite(surface.width)
        ? surface.width : FallbackSurfaceWidth;
    const float fontSize = std::clamp(config.textSize, 8.0f, 24.0f);
    const float lineHeight = std::ceil(fontSize * 1.38f);
    const float paddingX = std::max(3.0f, fontSize * 0.28f);
    const float marginX = std::max(6.0f, fontSize * 0.5f);
    const float sectionGap = std::max(8.0f, lineHeight * 0.55f);

    const std::string gameVersion = bettertools::core::gamehooks::gameVersion();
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

    if (config.showVersion) {
        DebugLine line;
        line.add("Minecraft ", color(betterf3::data::ColorMinecraftName, ColorRole::Label));
        line.add(gameVersion.empty() ? "Bedrock" : compactText(gameVersion, 44) + " (Bedrock)",
                 color(betterf3::data::ColorMinecraftValue, ColorRole::Emphasis));
        leftLines.push_back(std::move(line));
        hasLeftGroup = true;
    }

    if (config.showFps) {
        appendGroupSpacer(leftLines, hasLeftGroup, config.spaceModules);
        DebugLine line;
        line.add(std::to_string(m_fps) + " fps",
                 color(betterf3::data::fpsColor(m_fps), ColorRole::Emphasis));
        if (m_fps > 0) {
            char frameTime[32];
            std::snprintf(frameTime, sizeof(frameTime), "  /  %.1f ms",
                          1000.0 / static_cast<double>(m_fps));
            line.add(frameTime, color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        leftLines.push_back(std::move(line));
        hasLeftGroup = true;
    }

    if (config.showGameTick && world.hasPlayer && playerTickMs > 0.0f) {
        appendGroupSpacer(leftLines, hasLeftGroup, config.spaceModules);
        const float tps = std::clamp(1000.0f / playerTickMs, 0.0f, 20.0f);
        char tickText[80];
        std::snprintf(tickText, sizeof(tickText), "%.1f ms  (%.1f TPS)",
                      static_cast<double>(playerTickMs), static_cast<double>(tps));
        addKeyValue(leftLines, "Game Tick", tickText,
                    color(betterf3::data::ColorServerName, ColorRole::Label),
                    color(betterf3::data::ColorServerValue, ColorRole::Value));
        hasLeftGroup = true;
    }

    const bool showBlock = config.showBlockCoordinates && world.hasBlock;
    const bool showChunk = config.showChunkCoordinates && world.hasChunk;
    const bool showCoordinateGroup = world.hasPlayer &&
        (config.showCoordinates || showBlock || showChunk);
    if (showCoordinateGroup) {
        appendGroupSpacer(leftLines, hasLeftGroup, config.spaceModules);
        if (config.showCoordinates) {
            DebugLine line;
            line.add("XYZ: ", color(betterf3::data::ColorCoordsName, ColorRole::Label));
            line.add(betterf3::data::formatCoordinate(world.position.x) + "  ",
                     color(betterf3::data::ColorCoordX, ColorRole::Emphasis));
            line.add(betterf3::data::formatCoordinate(world.position.y) + "  ",
                     color(betterf3::data::ColorCoordY, ColorRole::Emphasis));
            line.add(betterf3::data::formatCoordinate(world.position.z),
                     color(betterf3::data::ColorCoordZ, ColorRole::Emphasis));
            leftLines.push_back(std::move(line));
        }
        if (showBlock) {
            DebugLine line;
            line.add("Block: ", color(betterf3::data::ColorCoordsName, ColorRole::Label));
            line.add(std::to_string(world.block.x) + "  ", color(betterf3::data::ColorCoordX, ColorRole::Emphasis));
            line.add(std::to_string(world.block.y) + "  ", color(betterf3::data::ColorCoordY, ColorRole::Emphasis));
            line.add(std::to_string(world.block.z), color(betterf3::data::ColorCoordZ, ColorRole::Emphasis));
            leftLines.push_back(std::move(line));
        }
        if (showChunk) {
            DebugLine relative;
            relative.add("Chunk Relative: ", color(betterf3::data::ColorChunksName, ColorRole::Label));
            relative.add(std::to_string(world.chunk.relativeX) + "  " +
                         std::to_string(world.chunk.relativeY) + "  " +
                         std::to_string(world.chunk.relativeZ),
                         color(betterf3::data::ColorChunksValue, ColorRole::Emphasis));
            leftLines.push_back(std::move(relative));

            DebugLine coordinates;
            coordinates.add("Chunk Coordinates: ", color(betterf3::data::ColorChunksName, ColorRole::Label));
            coordinates.add(std::to_string(world.chunk.chunkX) + "  " +
                            std::to_string(world.chunk.chunkY) + "  " +
                            std::to_string(world.chunk.chunkZ),
                            color(betterf3::data::ColorChunksValue, ColorRole::Emphasis));
            leftLines.push_back(std::move(coordinates));
        }
        hasLeftGroup = true;
    }

    const bool hasLocationGroup = world.hasPlayer && (
        (config.showFacing && world.hasRotation) || (config.showRotation && world.hasRotation) ||
        config.showDimension || config.showSpeed);
    if (hasLocationGroup) {
        appendGroupSpacer(leftLines, hasLeftGroup, config.spaceModules);
        if (config.showFacing && world.hasRotation) {
            addKeyValue(leftLines, "Facing", betterf3::data::facing(world.rotation.y),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showRotation && world.hasRotation) {
            addKeyValue(leftLines, "Rotation",
                        betterf3::data::formatRotation(world.rotation.y, world.rotation.x),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showDimension) {
            addKeyValue(leftLines, "Dimension", dimensionLabel(world.dimensionId),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showSpeed) {
            addKeyValue(leftLines, "Speed", formatSpeed(world.speed),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        hasLeftGroup = true;
    }

    const bool hasEnvironmentGroup = world.hasPlayer && (
        (config.showWorldTime && world.hasWorldTime) || (config.showWeather && world.hasWeather) ||
        (config.showLighting && world.hasBrightness) ||
        (config.showHighestBlock && world.hasHighestBlockQuery));
    if (hasEnvironmentGroup) {
        appendGroupSpacer(leftLines, hasLeftGroup, config.spaceModules);
        if (config.showWorldTime && world.hasWorldTime) {
            addKeyValue(leftLines, "World Time", betterf3::data::formatWorldClock(world.worldTicks),
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showWeather && world.hasWeather) {
            char weather[64];
            std::snprintf(weather, sizeof(weather), "%s  Rain %d%%  Thunder %d%%",
                          betterf3::data::weatherName(world.rainLevel, world.lightningLevel),
                          static_cast<int>(std::lround(std::clamp(world.rainLevel, 0.0f, 1.0f) * 100.0f)),
                          static_cast<int>(std::lround(std::clamp(world.lightningLevel, 0.0f, 1.0f) * 100.0f)));
            addKeyValue(leftLines, "Weather", weather,
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showLighting && world.hasBrightness) {
            addKeyValue(leftLines, "Light", std::to_string(world.lightLevel) + "/15 (combined brightness)",
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        if (config.showHighestBlock && world.hasHighestBlockQuery) {
            const std::string highest = world.hasHighestBlock
                ? std::to_string(world.highestBlockY)
                : (world.highestBlockScanning ? "Scanning..." : "None in height range");
            addKeyValue(leftLines, "Highest Solid Block", highest,
                        color(betterf3::data::ColorLocationName, ColorRole::Label),
                        color(betterf3::data::ColorLocationValue, ColorRole::Value));
        }
        hasLeftGroup = true;
    }

    if (world.hasPlayer && config.showNearbyEntities && world.hasEntities) {
        appendGroupSpacer(leftLines, hasLeftGroup, config.spaceModules);
        addKeyValue(leftLines, "Nearby Entities", std::to_string(world.entityTotal),
                    color(betterf3::data::ColorEntitiesName, ColorRole::Label),
                    color(betterf3::data::ColorEntitiesValue, ColorRole::Value));
        char entityCounts[80];
        std::snprintf(entityCounts, sizeof(entityCounts), "Players: %d  Mobs: %d  Other: %d",
                      world.entityPlayers, world.entityMobs,
                      std::max(0, world.entityTotal - world.entityPlayers - world.entityMobs));
        addKeyValue(leftLines, "Breakdown", entityCounts,
                    color(betterf3::data::ColorEntitiesName, ColorRole::Label),
                    color(betterf3::data::ColorEntitiesValue, ColorRole::Value));
    }

    if (config.showSystem) {
        addKeyValue(rightLines, "Local Time", localClock(),
                    color(betterf3::data::ColorSystemName, ColorRole::Label),
                    color(betterf3::data::ColorSystemValue, ColorRole::Value));
        addKeyValue(rightLines, "OS", system.os.empty() ? "Unknown" : compactText(system.os, 44),
                    color(betterf3::data::ColorSystemName, ColorRole::Label),
                    color(betterf3::data::ColorSystemValue, ColorRole::Value));
        addKeyValue(rightLines, "Runtime", "Bedrock Native",
                    color(betterf3::data::ColorSystemName, ColorRole::Label),
                    color(betterf3::data::ColorSystemValue, ColorRole::Value));
        addKeyValue(rightLines, "Memory Usage", formatMemoryUsage(system.memory),
                    color(betterf3::data::ColorSystemName, ColorRole::Label),
                    color(betterf3::data::ColorSystemValue, ColorRole::Value));
        addKeyValue(rightLines, "Process RSS", formatProcessMemory(system.memory.processRssKb),
                    color(betterf3::data::ColorSystemName, ColorRole::Label),
                    color(betterf3::data::ColorSystemValue, ColorRole::Value));
        std::string cpuText = system.cpuModel.empty() ? "Unavailable" : compactText(system.cpuModel, 56);
        if (system.cpuCores > 0) cpuText = std::to_string(system.cpuCores) + "x " + cpuText;
        addKeyValue(rightLines, "CPU", std::move(cpuText),
                    color(betterf3::data::ColorSystemName, ColorRole::Label),
                    color(betterf3::data::ColorSystemValue, ColorRole::Value));
        if (renderer.displayWidth > 0 && renderer.displayHeight > 0) {
            addKeyValue(rightLines, "Display", std::to_string(renderer.displayWidth) + " x " +
                        std::to_string(renderer.displayHeight),
                        color(betterf3::data::ColorSystemName, ColorRole::Label),
                        color(betterf3::data::ColorSystemValue, ColorRole::Value));
        }
        if (!renderer.vendor.empty()) {
            addKeyValue(rightLines, "GPU Vendor", compactText(renderer.vendor, 36),
                        color(betterf3::data::ColorSystemName, ColorRole::Label),
                        color(betterf3::data::ColorSystemValue, ColorRole::Value));
        }
        if (!renderer.renderer.empty()) {
            addKeyValue(rightLines, "GPU", compactText(renderer.renderer, 52),
                        color(betterf3::data::ColorSystemName, ColorRole::Label),
                        color(betterf3::data::ColorSystemValue, ColorRole::Value));
        }
        if (!renderer.version.empty()) {
            addKeyValue(rightLines, "Graphics API / Driver", compactText(renderer.version, 54),
                        color(betterf3::data::ColorSystemName, ColorRole::Label),
                        color(betterf3::data::ColorSystemValue, ColorRole::Value));
        }
        addKeyValue(rightLines, "Mod", std::string(bettertools::Name) + " v" +
                    std::string(bettertools::Version),
                    color(betterf3::data::ColorSystemName, ColorRole::Label),
                    color(betterf3::data::ColorSystemValue, ColorRole::Value));
    }

    if (config.showTarget) {
        appendGroupSpacer(rightLines, !rightLines.empty(), config.spaceModules);
        if (world.targetType == 0) {
            const auto& target = world.targetBlock;
            addKeyValue(rightLines, "Targeted Block",
                        std::to_string(target.x) + ", " + std::to_string(target.y) + ", " + std::to_string(target.z),
                        color(betterf3::data::ColorTargetName, ColorRole::Label),
                        color(betterf3::data::ColorTargetValue, ColorRole::Value));
            if (!world.targetBlockId.empty()) {
                addKeyValue(rightLines, "Block ID", world.targetBlockId,
                            color(betterf3::data::ColorTargetName, ColorRole::Label),
                            color(betterf3::data::ColorTargetValue, ColorRole::Value));
            }
            if (world.targetBlockFace >= 0) {
                addKeyValue(rightLines, "Block Face", betterf3::data::blockFace(world.targetBlockFace),
                            color(betterf3::data::ColorTargetName, ColorRole::Label),
                            color(betterf3::data::ColorTargetValue, ColorRole::Value));
            }
            if (world.targetLightEmission >= 0) {
                addKeyValue(rightLines, "Light Emission", std::to_string(world.targetLightEmission),
                            color(betterf3::data::ColorTargetName, ColorRole::Label),
                            color(betterf3::data::ColorTargetValue, ColorRole::Value));
            }
            if (world.hasTargetDistance) {
                char distance[48];
                std::snprintf(distance, sizeof(distance), "%.2f blocks", static_cast<double>(world.targetDistance));
                addKeyValue(rightLines, "Distance", distance,
                            color(betterf3::data::ColorTargetName, ColorRole::Label),
                            color(betterf3::data::ColorTargetValue, ColorRole::Value));
            }
            addKeyValue(rightLines, "Targeted Fluid", "Not exposed by Bedrock hit data",
                        color(betterf3::data::ColorTargetName, ColorRole::Label),
                        color(betterf3::data::ColorTargetValue, ColorRole::Value));
        } else if (world.targetType == 1) {
            addKeyValue(rightLines, "Targeted Entity",
                        world.targetEntityType.empty() ? "Entity" : world.targetEntityType,
                        color(betterf3::data::ColorTargetName, ColorRole::Label),
                        color(betterf3::data::ColorTargetValue, ColorRole::Value));
            if (world.hasTargetDistance) {
                char distance[48];
                std::snprintf(distance, sizeof(distance), "%.2f blocks", static_cast<double>(world.targetDistance));
                addKeyValue(rightLines, "Distance", distance,
                            color(betterf3::data::ColorTargetName, ColorRole::Label),
                            color(betterf3::data::ColorTargetValue, ColorRole::Value));
            }
        } else {
            addKeyValue(rightLines, "Target", "None",
                        color(betterf3::data::ColorTargetName, ColorRole::Label),
                        color(betterf3::data::ColorTargetValue, ColorRole::Value));
        }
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
    const float slideDistance = std::min(surfaceWidth * 0.35f, 360.0f) *
                                (1.0f - animationProgress);
    const auto animateCommands = [&](std::size_t first, float offsetX) {
        for (std::size_t i = first; i < commands.size(); ++i) {
            commands[i].x += offsetX;
            commands[i].color = multiplyAlpha(commands[i].color, animationProgress);
        }
    };
    if (!leftLines.empty()) {
        const std::size_t first = commands.size();
        drawColumn(commands, leftLines, config.x, config.y, leftWidth, false,
                   fontSize, lineHeight, paddingX, drawBackground, backgroundColor,
                   config.shadowText, config.whiteText);
        animateCommands(first, -slideDistance);
    }
    if (!rightLines.empty()) {
        const std::size_t first = commands.size();
        drawColumn(commands, rightLines, rightX, rightY, rightWidth, true,
                   fontSize, lineHeight, paddingX, drawBackground, backgroundColor,
                   config.shadowText, config.whiteText);
        animateCommands(first, slideDistance);
    }

    pl::modmenu::submitDrawCommands(moduleId, commands);
    submitEditor(leftWidth, leftHeight, rightX, rightY, rightWidth, rightHeight,
                 !rightLines.empty(), config);
    m_overlaySubmitted.store(true, std::memory_order_relaxed);
}

void BetterF3Module::onDisable() {
    m_overlayOpen.store(false, std::memory_order_relaxed);
    m_resetAnimator.store(true, std::memory_order_relaxed);
    {
        std::lock_guard worldUpdateLock(m_worldUpdateMutex);
        {
            std::lock_guard lock(m_telemetryMutex);
            m_worldTelemetry = {};
            m_previousPlayerTick = {};
            m_playerTickMs = 0.0f;
        }
        m_lastLevel = nullptr;
        m_hasSpeedSample = false;
        m_speed = 0.0f;
        m_lastEntityScan = {};
        m_entityTotal = 0;
        m_entityPlayers = 0;
        m_entityMobs = 0;
        m_highestBlockScanner.reset();
    }
    pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});
    pl::modmenu::submitHudEditorElements(moduleId, std::span<const pl::modmenu::HudEditorElement>{});
    m_overlaySubmitted.store(false, std::memory_order_relaxed);
}

void BetterF3Module::onMenuRegistered() {
    using namespace pl::modmenu;
    ConfigSchemaBuilder schema;
    schema.defaultCategory("information")
        .category("information", "Version & Performance", "Client version, FPS, and tick timing")
        .category("world", "Player & World", "Coordinates, dimension, movement, and nearby actors")
        .category("environment", "Environment", "World time, weather, lighting, and terrain")
        .category("target", "Crosshair Target", "Block and entity hit details")
        .category("system", "System & Graphics", "OS memory, CPU, display, and GPU telemetry")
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
    toggle("m_showVersion", "Bedrock Version", "information", "true");
    toggle("m_showFps", "FPS and Frame Time", "information", "true");
    toggle("m_showGameTick", "Game Tick / TPS", "information", "true");
    toggle("m_showCoordinates", "Precise Coordinates", "world", "true");
    toggle("m_showBlockCoordinates", "Block Coordinates", "world", "true");
    toggle("m_showChunkCoordinates", "Chunk Coordinates", "world", "true");
    toggle("m_showFacing", "Cardinal Direction", "world", "true");
    toggle("m_showRotation", "Yaw and Pitch", "world", "true");
    toggle("m_showDimension", "Dimension", "world", "true");
    toggle("m_showSpeed", "Movement Speed", "world", "true");
    toggle("m_showWorldTime", "World Time / Day", "environment", "true");
    toggle("m_showWeather", "Weather", "environment", "true");
    toggle("m_showLighting", "Block Brightness", "environment", "true");
    toggle("m_showHighestBlock", "Highest Solid Block", "environment", "true");
    toggle("m_showNearbyEntities", "Nearby Entity Counts", "world", "true");
    toggle("m_showSystem", "System and Graphics Telemetry", "system", "true");
    toggle("m_showTarget", "Crosshair Target Details", "target", "true");

    toggle("m_background", "Line Backgrounds", "appearance", "true");
    toggle("m_showF3Bottom", "Show F3 bottom", "appearance", "true");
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
    m_menuRegistered.store(true, std::memory_order_relaxed);
    registerOverlayButton();
}

void BetterF3Module::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    bool refreshF3Button = false;
    std::unique_lock lock(m_mutex);
    const bool oldShowF3Bottom = m_settings.showF3Bottom;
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
    readBool("m_showVersion", m_settings.showVersion);
    readBool("m_showFps", m_settings.showFps);
    readBool("m_showGameTick", m_settings.showGameTick);
    readBool("m_showCoordinates", m_settings.showCoordinates);
    readBool("m_showBlockCoordinates", m_settings.showBlockCoordinates);
    readBool("m_showChunkCoordinates", m_settings.showChunkCoordinates);
    readBool("m_showFacing", m_settings.showFacing);
    readBool("m_showRotation", m_settings.showRotation);
    readBool("m_showDimension", m_settings.showDimension);
    readBool("m_showSpeed", m_settings.showSpeed);
    readBool("m_showWorldTime", m_settings.showWorldTime);
    readBool("m_showWeather", m_settings.showWeather);
    readBool("m_showLighting", m_settings.showLighting);
    readBool("m_showHighestBlock", m_settings.showHighestBlock);
    readBool("m_showNearbyEntities", m_settings.showNearbyEntities);
    readBool("m_showSystem", m_settings.showSystem);
    readBool("m_showTarget", m_settings.showTarget);
    readBool("m_showF3Bottom", m_settings.showF3Bottom);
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
    refreshF3Button = oldShowF3Bottom != m_settings.showF3Bottom;
    lock.unlock();
    if (refreshF3Button && m_menuRegistered.load(std::memory_order_relaxed)) {
        registerOverlayButton();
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
    j["m_showVersion"] = m_settings.showVersion;
    j["m_showFps"] = m_settings.showFps;
    j["m_showGameTick"] = m_settings.showGameTick;
    j["m_showCoordinates"] = m_settings.showCoordinates;
    j["m_showBlockCoordinates"] = m_settings.showBlockCoordinates;
    j["m_showChunkCoordinates"] = m_settings.showChunkCoordinates;
    j["m_showFacing"] = m_settings.showFacing;
    j["m_showRotation"] = m_settings.showRotation;
    j["m_showDimension"] = m_settings.showDimension;
    j["m_showSpeed"] = m_settings.showSpeed;
    j["m_showWorldTime"] = m_settings.showWorldTime;
    j["m_showWeather"] = m_settings.showWeather;
    j["m_showLighting"] = m_settings.showLighting;
    j["m_showHighestBlock"] = m_settings.showHighestBlock;
    j["m_showNearbyEntities"] = m_settings.showNearbyEntities;
    j["m_showSystem"] = m_settings.showSystem;
    j["m_showTarget"] = m_settings.showTarget;
    j["m_showF3Bottom"] = m_settings.showF3Bottom;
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
