#include "commandhotkey.hpp"
#include "CommandText.hpp"
#include "core/GameHooks.hpp"
#include "modules/ModuleRegistry.hpp"
#include <bettertools/events/EventBus.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <memory>

namespace {
void sendCommand(const std::string& command) {
    using namespace bettertools;
    using memory::SignatureId;
    auto* client = static_cast<sdk::ClientInstance*>(core::gamehooks::clientInstance());
    if (!client || !client->localPlayer()) return;
    auto* sender = client->packetSender();
    const auto create = reinterpret_cast<std::shared_ptr<void> (*)(int)>(memory::resolve(SignatureId::MinecraftPacketsCreatePacket));
    const auto send = reinterpret_cast<void (*)(void*, void*)>(memory::resolve(SignatureId::LoopbackPacketSenderSendToServer));
    if (!sender || !create || !send) return;
    auto packet = create(77); // CommandRequest
    if (!packet) return;
    namespace offsets = sdk::offsets;
    auto* payload = static_cast<std::byte*>(packet.get()) + offsets::Packet::Size;
    sdk::field<std::string>(payload, offsets::CommandRequestPacketPayload::mCommand) = command;
    sdk::field<std::uint8_t>(payload, offsets::CommandRequestPacketPayload::mOrigin + offsets::CommandOriginData::mType) = 0;
    sdk::field<bool>(payload, offsets::CommandRequestPacketPayload::mInternalSource) = false;
    send(sender, packet.get());
}
}

CommandHotkeyModule::CommandHotkeyModule()
    : Module("Command Hotkey", "Run a configured Minecraft command with a keybind.") { hideInHudEditor = true; }

void CommandHotkeyModule::onInit() {
    using namespace bettertools::events;
    bus().subscribe<LocalPlayerTickEvent>([this](auto&) {
        std::string command;
        { std::lock_guard lock(m_mutex); command.swap(m_pending); }
        if (enabled && !command.empty() && !ModuleRegistry::get().keybindBlocked()) sendCommand(command);
    });
}

void CommandHotkeyModule::onDisable() {
    std::lock_guard lock(m_mutex);
    m_pending.clear();
    for (auto& binding : m_bindings) binding.down = false;
}

void CommandHotkeyModule::onKeybindEvent(const std::string& key, bool down) {
    if (key == "keybind") { Module::onKeybindEvent(key, down); return; }
    std::lock_guard lock(m_mutex);
    for (std::size_t i = 0; i < m_bindings.size(); ++i) {
        if (key != "commandKeybind" + std::to_string(i + 1)) continue;
        auto& binding = m_bindings[i];
        const bool pressed = down && !binding.down;
        binding.down = down;
        if (!enabled || !pressed) return;
        auto command = bettertools::commands::normalize(binding.command);
        if (!command.empty()) m_pending = std::move(command);
        return;
    }
}

void CommandHotkeyModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    std::lock_guard lock(m_mutex);
    for (std::size_t i = 0; i < m_bindings.size(); ++i) {
        const auto suffix = std::to_string(i + 1);
        m_bindings[i].command = j.value("command" + suffix, m_bindings[i].command);
        m_bindings[i].key = j.value("commandKeybind" + suffix, m_bindings[i].key);
    }
}

void CommandHotkeyModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    std::lock_guard lock(m_mutex);
    for (std::size_t i = 0; i < m_bindings.size(); ++i) {
        const auto suffix = std::to_string(i + 1);
        j["command" + suffix] = m_bindings[i].command;
        j["commandKeybind" + suffix] = m_bindings[i].key;
    }
}
