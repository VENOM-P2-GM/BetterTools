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
// Launcher overlay buttons dispatch their click callback on the Android UI
// thread, while packets must be built and sent on the game thread. Sends are
// therefore queued and drained from onFrame() instead of touching the network
// stack directly from the click handler.
//
// Chat transport: 1.26.70 moved player chat to ChatPacket (id 361, Mojang
// Managed Chat) and a modern server closes the connection when chat arrives as
// a legacy TextPacket. The module therefore sends an unsigned ChatPacket on
// 1.26.70+ (same shape a client uses when the chat service is unreachable) and
// keeps TextPacket for older builds. The ChatPacket layout is validated before
// it is written; on any mismatch the module falls back to TextPacket instead of
// writing into an unknown structure.
//
// Config keys (written by saveConfig, read by loadConfig):
//   cooldownTime       minimum delay between keyboard-triggered comments (ms)
//   m_buttonScale      uniform multiplier applied to every button
//   m_buttonOpacity    opacity baked into the SVG frame and label alpha
//   m_sendAsMe         send comments as "/me <text>" (default) instead of a chat packet
//   m_useTextPacket    with m_sendAsMe off, send the legacy TextPacket(9) even on
//                      1.26.70+ (the packet vanilla still uses for servers that
//                      do not run the signed chat service)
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
    void onFrame() override;
    void onDisable() override;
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

    // Queues a message for the next game-thread frame. Safe to call from the
    // launcher UI thread (button taps) and from the key hook.
    void queueComment(const std::string& text);

    void syncOverlayButtons();
    void unregisterOverlayButtons();

    // Sends one comment as chat. chat must run on the game thread: it touches
    // the packet factory and the network stack.
    static void sendChatMessage(const std::string& text, bool sendAsMe,
                                bool useTextPacket);
    // "/me" goes through a command packet, which needs no chat signature.
    static void sendMeCommand(const std::string& text, void* sender);

    // Guarded by m_mutex: the menu callback that edits comments can run on a
    // different thread than the game's key hook.
    mutable std::mutex m_mutex;
    std::vector<Comment> m_comments;
    // Tracks which key codes are currently held so an auto-repeat key-down
    // event does not send the same comment several times.
    std::vector<bool> m_keyDown;
    std::chrono::steady_clock::time_point m_lastSend{};

    // Messages waiting to be sent on the game thread, guarded by m_mutex and
    // drained by onFrame().
    std::vector<std::string> m_pendingComments;

    // Minimum time between keyboard-triggered comments. Button taps are
    // deliberate and bypass the cooldown.
    int m_cooldownMs = 300;

    // Uniform multiplier for the launcher-style button frame. Width/Height on
    // each Comment remain available for per-button sizing.
    float m_buttonScale = 1.0f;
    float m_buttonOpacity = 0.85f;

    // 1.26.70+ player chat is signed by the Mojang chat service. A packet built
    // by a mod stays unsigned, and receivers drop unsigned chat on policy, so
    // the message never shows. "/me" reaches chat through a command packet that
    // needs no signature and is available to every player (permission level 0),
    // so it is the default transport; switch the toggle off to send raw chat
    // packets instead (works on builds/servers that accept unsigned chat).
    bool m_sendAsMe = true;

    // 1.26.70+ clients normally build ChatPacket(361) for player chat, but that
    // packet is only accepted on a managed-chat session; a third-party server
    // still expects the legacy TextPacket(9). Switching this on keeps the old
    // packet on new builds, which is what makes comments work on servers.
    bool m_useTextPacket = false;
};
