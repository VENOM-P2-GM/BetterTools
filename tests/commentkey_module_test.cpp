// Host test: compile against nlohmann_json and preloader include directories.
#include "modules/misc/commentkey.hpp"
#include "modules/ModuleRegistry.hpp"
#include "modules/misc/commentkey_transport.hpp"

#include <cassert>
#include <string>
#include <unordered_map>
#include <vector>

#if defined(__ANDROID__)
static std::vector<std::string> diagnostics;
extern "C" int __android_log_write(int, const char* tag, const char* text) {
    assert(std::string(tag) == "BetterToolsCommentKey");
    diagnostics.emplace_back(text);
    return 1;
}
#endif
static std::vector<bool> observationStates;
namespace bettertools::commentkey {
std::function<void(const std::string&)> makeGameSender() { return {}; }
void setObservationEnabled(bool enabled) { observationStates.push_back(enabled); }
}
namespace {
std::unordered_map<std::string, pl::modmenu::ButtonInfo> buttons;
}
namespace pl::modmenu {
bool registerButton(const ButtonInfo& info) { return buttons.emplace(info.buttonId, info).second; }
void unregisterButton(std::string_view id) { buttons.erase(std::string(id)); }
}
ModuleRegistry& ModuleRegistry::get() { static ModuleRegistry registry; return registry; }
void ModuleRegistry::setKeybindBlocked(bool blocked) { mKeybindBlocked = blocked; }
bool ModuleRegistry::keybindBlocked() const { return mKeybindBlocked; }

int main() {
    std::vector<std::string> messages;
    {
        CommentKeyModule module;
        module.setMasterEnabled(true);
        assert(!observationStates.empty() && observationStates.back());
        nlohmann::json config = {
            {"m_comment1", true}, {"m_comment1Text", "hello"},
            {"m_comment1Keybind", 30}, {"cooldownTime", 300},
            {"m_comment2", true}, {"m_comment2Text", "two"},
            {"m_comment2Keybind", 31}
        };
        module.loadConfig(config);
        module.onInit();
        assert(buttons.size() == 2);
        auto& button = buttons.at("bettertools.CommentKey.Button1");
        assert(button.label == "hello");
        button.onEvent(button.buttonId, pl::modmenu::ButtonEvent::Click, 0);
#if defined(__ANDROID__)
        assert(diagnostics.back() == "button: sender unavailable");
#endif
        assert(!module.onKeyEvent(30, true)); // No transport: must not consume input.
        module.onKeyEvent(30, false);
        module.setSender([&](const std::string& s) { messages.push_back(s); });
        assert(module.onKeyEvent(30, true));
        assert(messages.empty());
        module.onClientUpdate();
        assert(messages.size() == 1 && messages[0] == "hello");
        assert(!module.onKeyEvent(30, true));
        button.onEvent(button.buttonId, pl::modmenu::ButtonEvent::Click, 0);
        assert(messages.size() == 1);
        module.onClientUpdate();
        assert(messages.size() == 2 && messages[1] == "hello");
#if defined(__ANDROID__)
        assert(diagnostics.back() == "queue: dispatching on client update");
#endif
        module.onKeyEvent(30, false);
        ModuleRegistry::get().setKeybindBlocked(true);
        assert(!module.onKeyEvent(31, true));
        module.onKeyEvent(31, false);
        ModuleRegistry::get().setKeybindBlocked(false);
        nlohmann::json saved;
        module.saveConfig(saved);
        assert(saved["m_comment1Text"] == "hello");
        assert(saved["m_comment2Keybind"] == 31);
        config["m_comment1Text"] = "changed";
        config["m_comment2"] = false;
        module.loadConfig(config);
        assert(buttons.size() == 1);
        assert(buttons.at("bettertools.CommentKey.Button1").label == "changed");
        const auto& queued = buttons.at("bettertools.CommentKey.Button1");
        queued.onEvent(queued.buttonId, pl::modmenu::ButtonEvent::Click, 0);
        module.setMasterEnabled(false);
        module.setMasterEnabled(true);
        module.onClientUpdate();
        assert(messages.size() == 2); // disabling discards pending sends
        module.setMasterEnabled(false);
        assert(!observationStates.back());
        const auto current = messages.size();
        const auto& disabled = buttons.at("bettertools.CommentKey.Button1");
        disabled.onEvent(disabled.buttonId, pl::modmenu::ButtonEvent::Click, 0);
        assert(messages.size() == current);
    }
    assert(buttons.empty());
#if defined(__ANDROID__)
    for (const auto& line : diagnostics) assert(line.find("hello") == std::string::npos);
#endif
}
