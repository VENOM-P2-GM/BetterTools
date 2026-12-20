#pragma once

#include "../Module.hpp"
#include <atomic>
#include <cstdint>

// Air Swing
//
// Vanilla Bedrock only swings the arm when the attack press actually does
// something — it connects with an entity, starts mining a block, or uses an
// item. Pressing attack at nothing (a whiff) leaves the arm still, which
// looks stiff when you keep tapping at the air between hits.
//
// This module watches the attack press — a mouse left-click, or the
// on-screen attack button, whose touch lives in its own overlay window and
// never reaches dispatchTouchEvent: the launcher converts that press into a
// synthetic primary mouse button inside libinbuiltmods.so, which this
// module hooks — gives the game a short window to turn that press into a
// real interaction, and calls the game's own swing function with
// SwingSource::Attack only when nothing happened — so a connected hit or a
// block break keeps its vanilla swing and never gets a double animation.
//
// World taps do NOT swing by default. The optional "Air Tap" toggle arms
// the same logic for classified touch taps: camera drags and taps that
// pressed a HUD control (jump / dpad / sneak / sprint — detected by
// move-input flags changing while the finger was down) or landed on the
// hotbar are still ignored.
//
// A finger held on the world for 350 ms makes the launcher's own
// PointerGesture emit a primary mouse press (its hold-to-attack), which
// the game accepts as an attack and swings on its own — module or not;
// MENU-mode taps emit one too. While this module is enabled the
// attack-button hook holds every world-origin primary press (and its
// release) back, so the world never attacks: only the on-screen attack
// button does. Raw touch still drives menus and blocks exactly as before.
//
// The swing runs through the game's LocalPlayerSwing signature, the same
// one the game itself uses, so the animation, timing, and first/third-person
// view behave exactly like a native swing. Screen taps (containers, chat)
// are ignored, and every press only ever produces at most one added swing.
class AirSwingModule final : public Module {
public:
    AirSwingModule();
    ~AirSwingModule() override;

    void onInit() override;
    void onEnable() override;
    void onDisable() override;
    void onFrame() override;
    bool onMouseEvent(int button, bool isDown) override;
    bool onTouchEvent(int action, int pointerId, float x, float y) override;
    void loadConfig(const nlohmann::json& j) override;
    void saveConfig(nlohmann::json& j) override;

    // SwingSource::Attack — the source the game uses for a plain attack.
    static constexpr std::uint8_t kAttackSwingSource = 4;

    // Called from the mouse callback when the attack button goes down.
    void onPress(std::int64_t nowNs);

    // Called when the press turned out to be a real interaction (entity
    // attack, block break start, item-as-attack): the game swings on its
    // own, so the pending whiff swing is dropped.
    void onInteracted();

    // Screen open/close tracking so taps on containers or chat never swing.
    void onScreen(bool opened);

    // Decides whether the pending press aged into a whiff and fires the
    // swing on the game thread. Driven from onFrame (every eglSwapBuffers)
    // so delay 0 means "the very next frame", not "the next 20 Hz tick".
    void onTick(std::int64_t nowNs);

    static AirSwingModule* instance();

    // Milliseconds to wait for a real interaction before counting the press
    // as a miss. 0 swings on the next render frame without waiting. Exposed
    // in the launcher menu as an int slider (0-200).
    int delayMs = 80;

    // Also treat classified taps on the world as an attack press (default
    // off: touching the world to look around must not swing the arm).
    bool airTap = false;

private:
    static AirSwingModule* s_instance;

    void clearPending();

    // Press timestamp in steady-clock nanoseconds; 0 = no press pending.
    std::atomic<std::int64_t> m_pressAtNs{0};
    // Set when the pending press produced a real game interaction.
    std::atomic<bool> m_interacted{false};
    // Open container/chat screens; taps there are not attack presses.
    std::atomic<int> m_screenDepth{0};

    // Per-finger tap tracking for the touch path. Only touched on the UI
    // thread (the touch callback), so it needs no synchronization.
    struct TouchTrack {
        bool active = false;
        int pointerId = -1;
        float startX = 0.f;
        float startY = 0.f;
        float lastX = 0.f;
        float lastY = 0.f;
        std::int64_t startNs = 0;
        // Move-input flags as they were before the game processed this
        // finger's DOWN; a change by UP time means the tap hit a control.
        std::uint32_t flagsAtDown = 0;
    };
    static constexpr int kMaxTrackedTouches = 4;
    TouchTrack m_touch[kMaxTrackedTouches]{};

    // bool swing(void* player, uint8_t source, bool offhand)
    using SwingFn = bool (*)(void*, std::uint8_t, bool);
    SwingFn m_swing = nullptr;
};
