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

    float range = 6.0f;
    float fov = 30.0f;
    float smoothness = 0.25f; // Per-frame interpolation amount.
    float aimStrength = 0.35f; // Maximum fraction of the remaining angle to correct.
    bool targetPlayers = true;
    bool targetMobs = true;
    bool visibilityCheck = true;
    bool horizontalAim = true;
    bool verticalAim = true;
    bool weaponOnly = false;
    int targetMode = 2; // Players, Mobs, Both.
    int aimPoint = 2; // Head, Chest, Center, Nearest Point.
    int targetSelection = 1; // Closest, Crosshair, Priority (health mode requires a verified health accessor).

private:
    void* m_trackedPlayer = nullptr;
    float m_desiredPitch = 0.0f;
    float m_desiredYaw = 0.0f;
    bool m_hasTarget = false;
    void* m_previousTarget = nullptr;
};
