#pragma once

#include "../Module.hpp"
#include <array>
#include <mutex>

class CommandHotkeyModule final : public Module {
public:
    CommandHotkeyModule();
    void onInit() override;
    void onDisable() override;
    void onKeybindEvent(const std::string& key, bool down) override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

private:
    struct Binding { std::string command; int key = 0; bool down = false; };
    std::array<Binding, 8> m_bindings;
    std::mutex m_mutex;
    std::string m_pending;
};
