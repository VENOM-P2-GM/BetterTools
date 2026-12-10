#pragma once

#include "../Module.hpp"

#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// Comment Hotkey
//
// Sends a saved chat message without opening the chat screen. Every slot can
// be bound to a keyboard key and is also exposed as a launcher overlay button,
// so the same comment can be sent from touch controls. Comments are plain chat
// text, not commands: use the Command Hotkey module for commands.
//
// The module owns eight fixed slots. A slot is enabled/disabled and configured
// from the launcher mod menu; enabling one registers a button whose stable id
// ("bettertools.CommentHotkey.ButtonN") lets LeviLauncher persist its own HUD
// position, exactly like the Command Hotkey buttons.
//
// Config keys (written by saveConfig, read by loadConfig):
//   cooldownTime       minimum delay between keyboard-triggered comments (ms)
//   m_buttonScale      uniform multiplier applied to every button
//   m_buttonOpacity    opacity baked into the SVG frame and label alpha
//   m_commentN         slot toggle
//   m_commentNText     the chat message
//   m_commentNKeybind  Android key code (0 = no keyboard binding)
//   m_commentNWidth    per-button width
//   m_commentNHeight   per-button height
//   m_commentNTextColor label color
class CommentHotkeyModule final : public Module {
public:
    static constexpr std::size_t MaxComments = 8;

    struct Comment {
        bool enabled = false;
        std::string text;
        int key = 0;
        float width = 64.0f;
        float height = 64.0f;
        std::uint32_t textColor = 0x373737;
    };

    CommentHotkeyModule();
    ~CommentHotkeyModule() override;

    void onInit() override;
    bool onKeyEvent(int key, bool isDown) override;

    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

    // Sends the given slot's comment when the module and the slot are enabled.
    // Called by the launcher overlay buttons.
    void sendComment(std::size_t index);

    // Snapshot of the configured slots, for tests and diagnostics.
    std::vector<Comment> comments() const;

private:
    void applyDefaultCommentsLocked();
    void normalizeCommentsLocked();

    void syncOverlayButtons();
    void unregisterOverlayButtons();

    static void sendTextPacket(const std::string& text);

    // Guarded by m_mutex: the menu callback that edits comments can run on a
    // different thread than the game's key hook.
    mutable std::mutex m_mutex;
    std::vector<Comment> m_comments;
    // Tracks which key codes are currently held so an auto-repeat key-down
    // event does not send the same comment several times.
    std::vector<bool> m_keyDown;
    std::chrono::steady_clock::time_point m_lastSend{};

    // Minimum time between keyboard-triggered comments. Button taps are
    // deliberate and bypass the cooldown.
    int m_cooldownMs = 300;

    // Uniform multiplier for the launcher-style button frame. Width/Height on
    // each Comment remain available for per-button sizing.
    float m_buttonScale = 1.0f;
    float m_buttonOpacity = 0.85f;
};
