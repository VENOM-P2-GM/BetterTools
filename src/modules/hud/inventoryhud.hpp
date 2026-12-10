#pragma once

#include "../Module.hpp"
#include <array>
#include <atomic>
#include <mutex>

class InventoryHudModule : public Module {
public:
    InventoryHudModule();
    void onInit() override;
    void onFrame() override;
    void onDisable() override;
    void onMenuRegistered() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

private:
    static void renderPass(void* context, void* font);
    void render(void* context, void* client);

    static constexpr int MainSlots = 27;
    static constexpr int HotbarSlots = 9;
    static constexpr int MaxSlots = MainSlots + HotbarSlots;
    struct Settings {
        float x = 24, y = 200;
        int columns = 9;
        float size = 32, gap = 4;
        bool hotbar = false;
        bool count = true, durability = true, hideInContainer = true;
        bool background = true;
        float opacity = 0.45f;
        std::string backgroundColor = "#000000", countColor = "#FFFFFF";
        float countSize = 12;
        float gridSize = 16, gridGap = 4, snapDistance = 12;
        bool snapGrid = true, snapElements = true, snapCenter = true;

        int rows() const;
        std::pair<float, float> position(int cell) const;
    };
    struct Slot {
        int count = 0, damage = 0, maxDamage = 0;
    };
    Settings settings();
    void clearSlots();
    std::mutex m_mutex;
    Settings m_settings;
    std::array<Slot, MaxSlots> m_slots{};
    std::atomic_int m_containerDepth{0};
};
