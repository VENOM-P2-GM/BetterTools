#pragma once

#include "../Module.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

class ArmorHudModule : public Module {
public:
    ArmorHudModule();
    ~ArmorHudModule() override;

    void onInit() override;
    void onDisable() override;
    void onFrame() override;
    void onMenuRegistered() override;
    bool onMenuConfigChanged(std::string_view key, std::string_view value) override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

    void renderNative(void* context, void* client);

private:
    struct SlotConfig {
        bool enabled;
        bool durability;
        float x;
        float y;
        float size;
    };

    struct SlotRuntime {
        std::atomic_bool hasItem{false};
        std::atomic_int damage{0};
        std::atomic_int maxDamage{0};
    };

    struct ConfigSnapshot {
        std::array<SlotConfig, 6> slots;
        bool hotbarBackground;
        bool showDamage;
        bool showRemaining;
        bool showMaxDurability;
        bool showPercentage;
        float durabilityTextSize;
        int durabilityTextPosition;
        float durabilityTextGap;
        std::uint32_t textColor;
        float gridSize;
        float gridGap;
        float snapThreshold;
        std::uint32_t snapFlags;
    };

    ConfigSnapshot snapshotConfig() const;
    void clearRuntime();
    void submitEditorElements(const ConfigSnapshot& config);

    mutable std::mutex m_configMutex;
    std::array<SlotRuntime, 6> m_runtime;

    bool m_helmet = true;
    bool m_helmetDurability = false;
    float hudHelmetPosX = 24.0f;
    float hudHelmetPosY = 80.0f;
    float m_helmetSize = 40.0f;

    bool m_chestplate = true;
    bool m_chestplateDurability = false;
    float hudChestplatePosX = 94.0f;
    float hudChestplatePosY = 80.0f;
    float m_chestplateSize = 40.0f;

    bool m_leggings = true;
    bool m_leggingsDurability = false;
    float hudLeggingsPosX = 24.0f;
    float hudLeggingsPosY = 142.0f;
    float m_leggingsSize = 40.0f;

    bool m_boots = true;
    bool m_bootsDurability = false;
    float hudBootsPosX = 94.0f;
    float hudBootsPosY = 142.0f;
    float m_bootsSize = 40.0f;

    bool m_offhand = true;
    bool m_offhandDurability = false;
    float hudOffhandPosX = 24.0f;
    float hudOffhandPosY = 204.0f;
    float m_offhandSize = 40.0f;

    bool m_mainhand = true;
    bool m_mainhandDurability = false;
    float hudMainhandPosX = 94.0f;
    float hudMainhandPosY = 204.0f;
    float m_mainhandSize = 40.0f;

    bool m_hotbarBackground = true;
    bool m_showDamage = true;
    bool m_showRemaining = true;
    bool m_showMaxDurability = true;
    bool m_showPercentage = true;
    float m_durabilityTextSize = 14.0f;
    int m_durabilityTextPosition = 0;
    float m_durabilityTextGap = 4.0f;
    std::string m_textColor = "#FFFFFF";
    float m_gridSize = 16.0f;
    float m_gridGap = 4.0f;
    float m_snapThreshold = 12.0f;
    bool m_snapToGrid = true;
    bool m_snapToElements = true;
    bool m_snapToScreenCenter = true;
};
