#pragma once

#include "../Module.hpp"
#include <algorithm>
#include <cmath>

class AimAssistModule final : public Module {
public:
    AimAssistModule();
    void onInit() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;
    void onLocalPlayerTick(void* player);
    void onClientUpdate(void* localPlayer);

    float range = 4.5f;
    float fov = 35.0f;
    float smoothness = 0.25f; // Per-tick interpolation amount; lower values turn more gradually.
    bool targetPlayers = true;
    bool targetMobs = false;

private:
    void* m_trackedPlayer = nullptr;
    float m_desiredPitch = 0.0f;
    float m_desiredYaw = 0.0f;
    bool m_hasTarget = false;
};
