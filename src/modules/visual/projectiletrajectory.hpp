#pragma once
#include "../Module.hpp"
#include <cstdint>
#include <string>

class ProjectileTrajectoryModule : public Module {
public:
    ProjectileTrajectoryModule();
    ~ProjectileTrajectoryModule() override;

    void onInit() override;
    void onEnable() override;
    void onDisable() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;
    bool onMouseEvent(int button, bool isDown) override;

    // Which items should show the preview
    bool m_enabledBow = true;
    bool m_enabledCrossbow = true;
    bool m_enabledTrident = true;
    bool m_enabledSnowball = true;
    bool m_enabledEgg = true;
    bool m_enabledEnderPearl = true;
    bool m_enabledPotion = true;
    bool m_enabledExpBottle = true;
    bool m_enabledFishingRod = true;
    bool m_enabledWindCharge = true;
    bool m_enabledFirework = true;
    bool m_enabledIceBall = true;

    // Trajectory line
    bool m_trajectory = true;
    float m_trajectoryThickness = 1.8f;
    float m_trajectoryOpacity = 0.95f;
    int m_trajectoryMaxSteps = 100;
    std::uint32_t m_trajectoryColor = 0xFF00FFFFu; // cyan
    bool m_trajectoryRainbow = false;
    bool m_trajectoryPulse = false;
    float m_trajectoryAnimationSpeed = 0.3f;
    bool m_trajectoryFromHand = true; // true = start from item/hand, false = from eye/crosshair
    float m_handForward = 0.30f;
    float m_handRight = 0.18f;
    float m_handDown = 0.20f;
    bool m_trajectoryFade = true; // fade alpha with distance
    float m_trajectoryFadePower = 0.7f; // 0 = no fade, 1 = fade to transparent

    // Hit highlight (block)
    bool m_hitHighlight = true;
    float m_hitHighlightThickness = 2.0f;
    float m_hitHighlightOpacity = 1.0f;
    float m_hitHighlightExpand = 0.012f;
    std::uint32_t m_hitHighlightColor = 0xFFFF5555u; // red

    // Entity highlight
    bool m_entityHighlight = true;
    std::uint32_t m_entityHighlightColor = 0xFFFFFF00u; // yellow
    float m_entityHighlightOpacity = 1.0f;

    // Physics tuning
    float m_bowPower = 3.0f;          // fully charged bow
    float m_crossbowPower = 3.15f;
    float m_tridentPower = 3.0f;
    float m_throwPower = 1.5f;        // snowball / egg / pearl
    float m_potionPower = 0.5f;
    float m_expBottlePower = 0.7f;
    float m_fishingRodPower = 0.9f;
    float m_windChargePower = 1.5f;
    float m_fireworkPower = 1.6f;
    float m_iceBallPower = 1.5f;
    float m_gravityMultiplier = 1.0f;

    // Bow drawing - true = only when drawing, false = always show (default false until reliable mobile detection via isUsingItem offset is found)
    bool m_bowOnlyWhenDrawing = false;
};
