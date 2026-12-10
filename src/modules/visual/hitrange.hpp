#pragma once

#include "../Module.hpp"
#include <cstdint>

class HitRangeModule : public Module {
public:
    HitRangeModule();
    ~HitRangeModule() override;

    void onInit() override;
    void onEnable() override;
    void onDisable() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

    // Fixed reach: 3.0 blocks — not configurable.
    static constexpr float kHitRange = 3.0f;

    bool showPlayers = true;
    bool showSelfRange = true;
    bool showEntities = false;
    bool occlusion = false;
    float lineThickness = 2.0f;
    float circleOpacity = 1.0f;
    std::uint32_t colorInRange = 0xFF00FF00;
    std::uint32_t colorOutOfRange = 0xFFFF0000;
    std::uint32_t colorSelfRange = 0xFF00FF00;
};
