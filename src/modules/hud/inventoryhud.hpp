#pragma once

#include "../Module.hpp"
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

    struct Settings {
        float x = 96.0f;
        float y = 80.0f;
        float size = 32.0f;
        bool hotbar = false;
    };
    Settings settings();
    std::mutex m_mutex;
    Settings m_settings;
};
