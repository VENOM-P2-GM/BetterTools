#include "commentkey.hpp"
#include "commentkey_transport.hpp"
#include "commentkey_diagnostics.hpp"
#include "../ModuleRegistry.hpp"

#include <pl/ModMenu.hpp>
#include <algorithm>
#include <chrono>
#include <string>
#include <utility>

namespace {
std::string buttonId(std::size_t index) {
    return "bettertools.CommentKey.Button" + std::to_string(index + 1);
}

// Limit launcher labels without cutting a multibyte UTF-8 character in half.
std::string buttonLabel(std::string text, std::size_t index) {
    if (text.empty()) return "Comment " + std::to_string(index + 1);
    if (text.size() <= 32) return text;
    std::size_t length = 32;
    while (length && (static_cast<unsigned char>(text[length]) & 0xc0) == 0x80) --length;
    text.resize(length);
    return text;
}
} // namespace

CommentKeyModule::CommentKeyModule(Sender sender)
    : Module("CommentKey", "Experimental saved chat shortcuts. Only the validated 1.26.70 Android build is supported."),
      mSender(std::move(sender)) {
    hideInHudEditor = true;
}

CommentKeyModule::~CommentKeyModule() {
    bettertools::commentkey::setObservationEnabled(false);
    unregisterButtons();
}
void CommentKeyModule::onInit() {
    bool ready;
    {
        std::lock_guard lock(mMutex);
        if (!mSender) mSender = bettertools::commentkey::makeGameSender();
        ready = static_cast<bool>(mSender);
    }
    bettertools::commentkey::diagnostic(ready ? "init: sender ready" : "init: sender unavailable");
    syncButtons();
}
void CommentKeyModule::onEnable() {
    bettertools::commentkey::diagnostic("module: enabled");
    bettertools::commentkey::setObservationEnabled(true);
}
void CommentKeyModule::onDisable() {
    bettertools::commentkey::setObservationEnabled(false);
    bettertools::commentkey::diagnostic("module: disabled; pending messages cleared");
    std::lock_guard lock(mMutex);
    mInput.clearHeldKeys();
    mPending.clear();
}

void CommentKeyModule::onClientUpdate() {
    Sender sender;
    std::string message;
    {
        std::lock_guard lock(mMutex);
        if (!enabled || !mSender || mPending.empty()) return;
        sender = mSender;
        message = std::move(mPending.front());
        mPending.pop_front();
    }
    bettertools::commentkey::diagnostic("queue: dispatching on client update");
    sender(message);
}

void CommentKeyModule::setSender(Sender sender) {
    std::lock_guard lock(mMutex);
    mSender = std::move(sender);
    mPending.clear();
    mInput.clearHeldKeys();
}

bool CommentKeyModule::onKeyEvent(int key, bool down) {
    std::lock_guard lock(mMutex);
    const bool ready = enabled && static_cast<bool>(mSender);
    auto result = mInput.keyEvent(key, down, ready,
                                  ModuleRegistry::get().keybindBlocked(),
                                  bettertools::commentkey::InputPolicy::Clock::now());
    if (result.message && !result.message->empty() && result.message->size() <= 256 &&
        result.message->front() != '/' && mPending.size() < 8)
        mPending.push_back(std::move(*result.message));
    return result.consumed;
}

void CommentKeyModule::sendButton(std::size_t index) {
    using bettertools::commentkey::diagnostic;
    std::lock_guard lock(mMutex);
    if (!enabled) { diagnostic("button: module disabled"); return; }
    if (!mSender) { diagnostic("button: sender unavailable"); return; }
    auto message = mInput.button(index, true);
    if (!message) { diagnostic("button: slot disabled or empty"); return; }
    if (message->size() > 256) { diagnostic("button: message exceeds 256 bytes"); return; }
    if (message->front() == '/') { diagnostic("button: commands are not supported"); return; }
    if (mPending.size() >= 8) { diagnostic("button: queue full"); return; }
    mPending.push_back(std::move(*message));
    diagnostic("button: queued");
}

void CommentKeyModule::unregisterButtons() {
    for (std::size_t i = 0; i < bettertools::commentkey::SlotCount; ++i)
        pl::modmenu::unregisterButton(buttonId(i));
}

void CommentKeyModule::syncButtons() {
    std::array<bettertools::commentkey::Slot, bettertools::commentkey::SlotCount> slots;
    {
        std::lock_guard lock(mMutex);
        slots = mInput.slots;
    }
    unregisterButtons();
    for (std::size_t i = 0; i < slots.size(); ++i) {
        if (!slots[i].enabled) continue;
        const std::string display = "Comment " + std::to_string(i + 1);
        pl::modmenu::ButtonBuilder builder(buttonId(i), display);
        builder.moduleId(moduleId)
            .label(buttonLabel(slots[i].text, i))
            .behavior(pl::modmenu::ButtonBehavior::Click)
            .defaultVisible(true)
            .stylePreset(pl::modmenu::ButtonStylePreset::Keycap)
            .sizeScale(1.0f, 1.0f)
            .onEvent([this, i](std::string_view, pl::modmenu::ButtonEvent event, float) {
                if (event == pl::modmenu::ButtonEvent::Click) {
                    bettertools::commentkey::diagnostic("overlay: click event");
                    sendButton(i);
                } else if (event == pl::modmenu::ButtonEvent::Down) {
                    bettertools::commentkey::diagnostic("overlay: down event");
                } else if (event == pl::modmenu::ButtonEvent::Up) {
                    bettertools::commentkey::diagnostic("overlay: up event");
                }
            });
        (void)builder.registerButton();
    }
}

void CommentKeyModule::loadConfig(const nlohmann::json& config) {
    Module::loadConfig(config);
    bool changed = false;
    {
        std::lock_guard lock(mMutex);
        if (config.contains("cooldownTime") && config["cooldownTime"].is_number_integer())
            mInput.cooldown = std::chrono::milliseconds(
                std::clamp(config["cooldownTime"].get<int>(), 0, 24000));
        for (std::size_t i = 0; i < mInput.slots.size(); ++i) {
            auto& slot = mInput.slots[i];
            const std::string prefix = "m_comment" + std::to_string(i + 1);
            const bool oldEnabled = slot.enabled;
            const std::string oldText = slot.text;
            if (config.contains(prefix) && config[prefix].is_boolean())
                slot.enabled = config[prefix].get<bool>();
            if (config.contains(prefix + "Text") && config[prefix + "Text"].is_string())
                slot.text = config[prefix + "Text"].get<std::string>();
            if (config.contains(prefix + "Keybind") && config[prefix + "Keybind"].is_number_integer())
                slot.key = std::clamp(config[prefix + "Keybind"].get<int>(), 0,
                                      bettertools::commentkey::MaxKeyCode);
            changed = changed || oldEnabled != slot.enabled || oldText != slot.text;
        }
    }
    if (changed) syncButtons();
}

void CommentKeyModule::saveConfig(nlohmann::json& config) {
    Module::saveConfig(config);
    std::lock_guard lock(mMutex);
    config["cooldownTime"] = mInput.cooldown.count();
    for (std::size_t i = 0; i < mInput.slots.size(); ++i) {
        const auto& slot = mInput.slots[i];
        const std::string prefix = "m_comment" + std::to_string(i + 1);
        config[prefix] = slot.enabled;
        config[prefix + "Text"] = slot.text;
        config[prefix + "Keybind"] = slot.key;
    }
}
