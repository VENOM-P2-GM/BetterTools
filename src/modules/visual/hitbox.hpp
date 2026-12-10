#pragma once

#include "../Module.hpp"
#include <bettertools/sdk/Types.hpp>
#include <string>
#include <cstdint>

class HitboxModule : public Module {
public:
    HitboxModule();
    ~HitboxModule() override;

    void onInit() override;
    void onEnable() override;
    void onDisable() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

    
    bool showEntities = true;
    bool showItems = true;
    bool smoothBoxes = true;
    bool hitboxIndicator = false;
    float lineThickness = 1.0f;
    std::uint32_t itemColor = 0xFFFFFFFF;
    std::uint32_t indicatorActiveColor = 0xFFFF5555;
    std::uint32_t indicatorDefaultColor = 0xFFFFFFFF;
    bool showPlayers = true;
    bool showSelf = true;
    bool showEyeLine = true;
    bool showLookLine = true;
    float lookLineLength = 2.0f;

    
    uint32_t hitboxColor = 0xFFFFFFFF;   
    uint32_t eyeLineColor = 0xFFFF0000;  
    uint32_t lookLineColor = 0xFF0000FF;
};
