#pragma once

#include "../Module.hpp"
#include "betterf3_data.hpp"

#include <bettertools/sdk/Types.hpp>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>

class BetterF3Module : public Module {
public:
    BetterF3Module();

    void onInit() override;
    void onFrame() override;
    void onDisable() override;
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
        bool showFps = true;
        bool showCoordinates = true;
        bool showBlockCoordinates = true;
        bool showChunkCoordinates = true;
        bool showFacing = true;
        bool showRotation = true;
        bool showDimension = true;
        bool showSpeed = true;
        bool showTarget = true;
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

    Settings settings() const;
    void updateFps(std::chrono::steady_clock::time_point now);
    void updateSpeed(const void* level, const bettertools::sdk::Vec3& position,
                     std::chrono::steady_clock::time_point now);
    void submitEditor(float leftWidth, float leftHeight,
                      float rightX, float rightY, float rightWidth, float rightHeight,
                      bool showRight, const Settings& config) const;

    mutable std::mutex m_mutex;
    Settings m_settings;

    std::chrono::steady_clock::time_point m_fpsWindowStart{};
    std::uint32_t m_fpsFrameCount = 0;
    int m_fps = 0;
    const void* m_lastLevel = nullptr;
    std::chrono::steady_clock::time_point m_lastSpeedSample{};
    bettertools::sdk::Vec3 m_lastPosition{};
    bool m_hasSpeedSample = false;
    float m_speed = 0.0f;
};
