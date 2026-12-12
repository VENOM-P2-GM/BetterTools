#pragma once

#include "../Module.hpp"
#include <cstdint>

class BlockOutlineModule final : public Module {
public:
    BlockOutlineModule();
    ~BlockOutlineModule() override;

    void onInit() override;
    void onEnable() override;
    void onDisable() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

    bool showOutline = true;
    bool showFace = true;
    bool outlineOnly = false;
    bool rainbow = false;
    bool pulse = false;
    float lineThickness = 2.0f;
    float expansion = 0.003f;
    float opacity = 1.0f;
    float animationSpeed = 0.2f;
    std::uint32_t color = 0xFF55AAFFu;
    std::uint32_t faceColor = 0x6655AAFFu;
};
