#pragma once

#include "../Module.hpp"
#include "betterf3_animation.hpp"
#include "betterf3_data.hpp"
#include "betterf3_telemetry.hpp"

#include <bettertools/sdk/Types.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

class BetterF3Module : public Module {
public:
    BetterF3Module();
    ~BetterF3Module() override;

    void onInit() override;
    void onEnable() override;
    void onFrame() override;
    void onDisable() override;
    bool onKeyEvent(int keyCode, bool isDown) override;
    void onMenuRegistered() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

private:
    struct Settings {
        float x = 8.0f;
        float y = 8.0f;
        float rightX = -1.0f;
        float rightY = -1.0f;
        float textSize = 14.0f;
        float backgroundOpacity = betterf3::data::DefaultBackgroundOpacity;
        float gridSize = 16.0f;
        float gridGap = 4.0f;
        float snapDistance = 12.0f;
        bool showVersion = true;
        bool showFps = true;
        bool showGameTick = true;
        bool showCoordinates = true;
        bool showBlockCoordinates = true;
        bool showChunkCoordinates = true;
        bool showFacing = true;
        bool showRotation = true;
        bool showDimension = true;
        bool showSpeed = true;
        bool showWorldTime = true;
        bool showWeather = true;
        bool showLighting = true;
        bool showHighestBlock = true;
        bool showNearbyEntities = true;
        bool showSystem = true;
        bool showTarget = true;
        bool showF3Bottom = true;
        bool background = true;
        bool shadowText = true;
        bool whiteText = false;
        bool spaceModules = true;
        bool classicColors = true;
        bool snapGrid = true;
        bool snapElements = true;
        bool snapCenter = true;
        std::string backgroundColor = "#505050";
        std::string accentColor = "#55D7FF";
        std::string textColor = "#F0F4F8";
        std::string labelColor = "#AEBECD";
    };

    struct WorldTelemetry {
        bool hasPlayer = false;
        bettertools::sdk::Vec3 position{};
        bool hasRotation = false;
        bettertools::sdk::Vec2 rotation{};
        float speed = 0.0f;
        int dimensionId = -1;
        bool hasBlock = false;
        betterf3::data::BlockPosition block{};
        bool hasChunk = false;
        betterf3::data::ChunkCoordinates chunk{};
        bool hasBrightness = false;
        int lightLevel = 0;
        bool hasWorldTime = false;
        std::int32_t worldTicks = 0;
        bool hasWeather = false;
        float rainLevel = 0.0f;
        float lightningLevel = 0.0f;
        bool hasHighestBlockQuery = false;
        bool hasHighestBlock = false;
        bool highestBlockScanning = false;
        int highestBlockY = 0;
        bool hasEntities = false;
        int entityTotal = 0;
        int entityPlayers = 0;
        int entityMobs = 0;
        int targetType = -1;
        bettertools::sdk::BlockPos targetBlock{};
        int targetBlockFace = -1;
        std::string targetBlockId;
        int targetLightEmission = -1;
        std::string targetEntityType;
        bool hasTargetDistance = false;
        float targetDistance = 0.0f;
    };

    Settings settings() const;
    void toggleOverlay() noexcept;
    void setOverlayOpen(bool open) noexcept;
    void onF3ButtonClick();
    void registerOverlayButton();
    void clearOverlay();
    void updateFps(std::chrono::steady_clock::time_point now);
    void updateSpeed(const void* level, const bettertools::sdk::Vec3& position,
                     std::chrono::steady_clock::time_point now);
    void updateWorldTelemetry(void* player, std::chrono::steady_clock::time_point now);
    void updateSystemTelemetry(std::chrono::steady_clock::time_point now);
    void updateRendererTelemetry(std::chrono::steady_clock::time_point now);
    void submitEditor(float leftWidth, float leftHeight,
                      float rightX, float rightY, float rightWidth, float rightHeight,
                      bool showRight, const Settings& config) const;

    mutable std::mutex m_mutex;
    Settings m_settings;
    std::atomic<bool> m_overlayOpen{true};
    std::atomic<bool> m_resetAnimator{true};
    std::atomic<bool> m_overlaySubmitted{false};
    std::atomic<bool> m_menuRegistered{false};
    betterf3::animation::SlideAnimator m_overlayAnimator;
    std::chrono::steady_clock::time_point m_lastFrameTime{};

    std::chrono::steady_clock::time_point m_fpsWindowStart{};
    std::uint32_t m_fpsFrameCount = 0;
    int m_fps = 0;
    const void* m_lastLevel = nullptr;
    std::chrono::steady_clock::time_point m_lastSpeedSample{};
    bettertools::sdk::Vec3 m_lastPosition{};
    bool m_hasSpeedSample = false;
    float m_speed = 0.0f;

    mutable std::mutex m_telemetryMutex;
    std::mutex m_worldUpdateMutex;
    std::chrono::steady_clock::time_point m_previousPlayerTick{};
    float m_playerTickMs = 0.0f;
    WorldTelemetry m_worldTelemetry;
    betterf3::telemetry::SystemSnapshot m_systemTelemetry;
    betterf3::telemetry::RendererSnapshot m_rendererTelemetry;
    std::chrono::steady_clock::time_point m_lastSystemSample{};
    std::chrono::steady_clock::time_point m_lastRendererSample{};

    betterf3::data::HighestBlockScanner m_highestBlockScanner;
    std::chrono::steady_clock::time_point m_lastEntityScan{};
    int m_entityTotal = 0;
    int m_entityPlayers = 0;
    int m_entityMobs = 0;
};
