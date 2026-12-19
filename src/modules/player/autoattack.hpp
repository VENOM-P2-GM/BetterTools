#pragma once

#include "../Module.hpp"
#include <chrono>

class AutoAttackModule final : public Module {
public:
    AutoAttackModule();
    void onInit() override;
    void onClientUpdate(void* clientInstance);
    void onEnable() override;
    void onDisable() override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

    int minCps = 8;
    int maxCps = 12;

private:
    std::chrono::steady_clock::time_point m_nextAttack{};
};
