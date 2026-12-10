#pragma once

#include "../Module.hpp"
#include <cstdint>
#include <mutex>

class WorldEffectModule : public Module {
public:
    enum class Kind { Jump, Damage, Wings };
    struct Settings {
        float effectDuration = 1.2f, effectSize = 1.0f, effectSpeed = 1.0f, rainbowSpeed = 1.0f;
        bool rainbow = false, showPlayers = true, showMobs = true;
        std::uint32_t color = 0xFF55DDFF;
        int style = 0;
    };
    WorldEffectModule(const char* name, const char* description, Kind kind);
    void onInit() override;
    void onDisable() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;
    Settings settings();

private:
    Kind m_kind;
    Settings m_settings;
    std::mutex m_mutex;
};

class JumpCircleModule final : public WorldEffectModule {
public:
    JumpCircleModule() : WorldEffectModule("Jump Circle", "Draws a ring on takeoff and landing.", Kind::Jump) {}
};
class DamageCircleModule final : public WorldEffectModule {
public:
    DamageCircleModule() : WorldEffectModule("Damage Circle", "Draws a moving ring after damage.", Kind::Damage) {}
};
class WingsModule final : public WorldEffectModule {
public:
    WingsModule() : WorldEffectModule("Wings", "Renders animated cosmetic wings in third person.", Kind::Wings) {}
};
