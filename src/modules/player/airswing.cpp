#include "airswing.hpp"

#include "core/memory/Hooks.hpp"

#include <bettertools/events/EventBus.hpp>
#include <bettertools/events/GameModeActionEvent.hpp>
#include <bettertools/events/ScreenStateEvent.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <bettertools/sdk/input/MoveInput.hpp>
#include <bettertools/sdk/world/Actor.hpp>
#include <pl/ModMenu.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <jni.h>
#include <string>
#include <vector>

AirSwingModule* AirSwingModule::s_instance = nullptr;

namespace {

std::int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// --- on-screen attack button --------------------------------------------
// The attack button is an overlay window of its own, so its touch never
// reaches MinecraftActivity.dispatchTouchEvent. The launcher turns the
// press into PojavControlsMod.nativeSendMouseButton(BUTTON_PRIMARY, ...)
// inside libinbuiltmods.so — hook that JNI export so a button press arms
// the same whiff logic as a mouse click. The library is loaded lazily with
// the mod, so resolution is retried from onFrame until it appears.
//
// A world touch can reach the same native call: holding a finger on the
// world for 350 ms makes PointerGesture startHold() emit PRIMARY down.
// The two are only told apart by the Java call stack — the world path
// always runs inside PointerGesture / RuntimeSurface frames. The verdict
// is published so onMouseEvent (which the launcher may also mirror the
// press into) can follow it instead of arming a second time.
using SendMouseButtonFn = void (*)(JNIEnv*, jclass, jint, jboolean);
SendMouseButtonFn g_origSendMouseButton = nullptr;
std::atomic<std::int64_t> g_originVerdictNs{0};
std::atomic<bool> g_originIsAttackButton{false};

// Diagnostic counters, surfaced as an on-screen line while the module is
// enabled (see onFrame) so a test recording shows where each press came
// from: btn = armed by the attack button, wrld = world press held back,
// mouse = armed from a mirrored mouse event, tap = armed by Air Tap.
std::atomic<unsigned> g_diagBtnArm{0};
std::atomic<unsigned> g_diagWorldSkip{0};
std::atomic<unsigned> g_diagMouseArm{0};
std::atomic<unsigned> g_diagTapArm{0};
std::atomic<int> g_diagLast{0};  // 0 none, 1 btn, 2 world, 3 mouse, 4 tap

// A world-origin primary press that was held back (its release must be
// held back too, so the game never sees a dangling release; a press that
// started while the module was off keeps its flag clear and the release
// passes through).
std::atomic<bool> g_worldHeldBack{false};

// True when the Java stack of the current press comes from a control
// button (RuntimeButton / handleSpecialAction) rather than the world
// gesture. Fails open to "button": a stack hiccup must never break the
// attack button itself.
bool pressCameFromAttackButton(JNIEnv* env) {
    if (!env) return true;
    if (env->PushLocalFrame(32) != 0) return true;
    bool fromButton = true;
    do {
        jclass threadCls = env->FindClass("java/lang/Thread");
        if (!threadCls) { env->ExceptionClear(); break; }
        jmethodID current = env->GetStaticMethodID(threadCls, "currentThread", "()Ljava/lang/Thread;");
        jmethodID getStack =
            env->GetMethodID(threadCls, "getStackTrace", "()[Ljava/lang/StackTraceElement;");
        if (!current || !getStack) { env->ExceptionClear(); break; }
        jobject thread = env->CallStaticObjectMethod(threadCls, current);
        auto stack = reinterpret_cast<jobjectArray>(env->CallObjectMethod(thread, getStack));
        if (env->ExceptionCheck() || !stack) { env->ExceptionClear(); break; }
        jclass steCls = env->FindClass("java/lang/StackTraceElement");
        jmethodID getClassName = steCls ? env->GetMethodID(steCls, "getClassName", "()Ljava/lang/String;")
                                        : nullptr;
        if (!getClassName) { env->ExceptionClear(); break; }
        const jsize n = env->GetArrayLength(stack);
        for (jsize i = 0; i < n; ++i) {
            jobject element = env->GetObjectArrayElement(stack, i);
            if (!element) continue;
            auto name = reinterpret_cast<jstring>(env->CallObjectMethod(element, getClassName));
            if (name) {
                const char* cls = env->GetStringUTFChars(name, nullptr);
                if (cls) {
                    // World touches: PointerGesture.startHold()/up() or the
                    // RuntimeSurface that owns the gesture.
                    if (std::strstr(cls, "PointerGesture") ||
                        std::strstr(cls, "RuntimeSurface")) {
                        fromButton = false;
                    }
                    env->ReleaseStringUTFChars(name, cls);
                }
            }
            env->DeleteLocalRef(element);
            if (!fromButton) break;
        }
    } while (false);
    env->PopLocalFrame(nullptr);
    return fromButton;
}

void attackButtonDetour(JNIEnv* env, jclass cls, jint button, jboolean down) {
    // MotionEvent.BUTTON_PRIMARY — the left/attack button; other buttons
    // (right/middle click emulation) pass through untouched.
    if (button != 1) {
        if (g_origSendMouseButton) g_origSendMouseButton(env, cls, button, down);
        return;
    }

    auto* self = AirSwingModule::instance();
    const bool enabled = self && self->enabled;
    auto forward = [=](jboolean d) {
        if (g_origSendMouseButton) g_origSendMouseButton(env, cls, 1, d);
    };

    if (!enabled) {
        // Module off: stock launcher behaviour, nothing held back.
        g_worldHeldBack.store(false, std::memory_order_relaxed);
        forward(down);
        return;
    }

    if (down) {
        const bool fromButton = pressCameFromAttackButton(env);
        g_originIsAttackButton.store(fromButton, std::memory_order_relaxed);
        g_originVerdictNs.store(nowNs(), std::memory_order_release);
        if (fromButton) {
            g_diagBtnArm.fetch_add(1, std::memory_order_relaxed);
            g_diagLast.store(1, std::memory_order_relaxed);
            forward(true);
            self->onPress(nowNs());
            return;
        }
        // World press (PointerGesture hold-to-attack, MENU-mode tap):
        // held back — the game must not attack, and therefore must not
        // swing, from a finger anywhere except the attack button.
        g_worldHeldBack.store(true, std::memory_order_relaxed);
        g_diagWorldSkip.fetch_add(1, std::memory_order_relaxed);
        g_diagLast.store(2, std::memory_order_relaxed);
        return;
    }

    // ---- release ----
    // The attack button's own release always passes; it shares no state
    // with a world press, so the two can interleave safely.
    if (pressCameFromAttackButton(env)) {
        forward(false);
        return;
    }
    // World release: drop it iff its press was held back (otherwise the
    // press went out while the module was off and still needs its lift).
    if (g_worldHeldBack.exchange(false, std::memory_order_acq_rel)) return;
    forward(false);
}

void tryHookAttackButton() {
    if (g_origSendMouseButton) return;
    // RTLD_NOLOAD only: the library must already be initialized by the
    // launcher; loading it early would run its static initializers out of
    // order. Absent until the PojavControls mod initializes — retried.
    void* handle = dlopen("libinbuiltmods.so", RTLD_NOW | RTLD_NOLOAD);
    if (!handle) return;
    void* target = dlsym(
        handle,
        "Java_org_levimc_launcher_core_mods_inbuilt_nativemod_"
        "PojavControlsMod_nativeSendMouseButton");
    if (target) {
        bettertools::hooks::install(target, reinterpret_cast<void*>(attackButtonDetour),
                                    reinterpret_cast<void**>(&g_origSendMouseButton));
    }
    dlclose(handle);
}

// Android MotionEvent actions, passed through untouched by the launcher.
constexpr int kActionDown = 0;
constexpr int kActionUp = 1;
constexpr int kActionMove = 2;
constexpr int kActionCancel = 3;
constexpr int kActionPointerDown = 5;
constexpr int kActionPointerUp = 6;

// A tap is a press that stayed inside a small circle for a short time;
// anything longer or farther is a camera drag or a held control.
constexpr std::int64_t kTapMaxNs = 400'000'000;  // 400 ms
constexpr float kTapMaxDriftPx = 30.f;
// The hotbar sits in the bottom-center strip of the screen; taps there
// switch items and must not swing. (Relative to the HUD surface size.)
constexpr float kHotbarTop = 0.84f;
constexpr float kHotbarLeft = 0.15f;
constexpr float kHotbarRight = 0.85f;

// Move-input bits a HUD control can change while a finger is down: sneak,
// jump, sprint, the four dpad directions, their press/release edges, and
// the two analog-vector bits packed by snapshotMoveFlags(). Diffing only
// these bits keeps unrelated raw-input churn from swallowing taps.
constexpr std::uint32_t kControlFlagMask =
    (1u << 0)   // SneakDown
    | (1u << 7)  // JumpDown
    | (1u << 8)  // SprintDown
    | (1u << 13) | (1u << 14) | (1u << 15) | (1u << 16)  // Up/Down/Left/Right
    | (1u << 23)  // SneakInputWasPressed
    | (1u << 25)  // JumpInputWasPressed
    | (1u << 26)  // JumpInputCurrentlyDown
    | (1u << 27) | (1u << 28);  // analog move vector (x/y), packed below

// Snapshot of the raw move-input state before the game processes the current
// touch. Read on the UI thread; plain loads of game memory, no locks.
std::uint32_t snapshotMoveFlags() {
    namespace sdk = bettertools::sdk;
    auto* instance = sdk::ClientInstance::current();
    if (!instance) return 0;
    auto* player = instance->localPlayer();
    if (!player) return 0;
    auto* move = sdk::moveInputComponent(player);
    if (!move) return 0;
    const auto& raw = move->mRawInputState;
    std::uint32_t snap = raw.mFlagValues.value;
    if (std::fabs(raw.mAnalogMoveVector.x) > 0.01f) snap |= 1u << 27;
    if (std::fabs(raw.mAnalogMoveVector.y) > 0.01f) snap |= 1u << 28;
    return snap;
}

}  // namespace

AirSwingModule::AirSwingModule()
    : Module("Air Swing",
             "Swings your arm when you press attack and the press hits "
             "nothing — vanilla Bedrock only swings on a connected hit.") {
    s_instance = this;
}

AirSwingModule::~AirSwingModule() {
    if (s_instance == this) s_instance = nullptr;
}

AirSwingModule* AirSwingModule::instance() {
    return s_instance;
}

void AirSwingModule::onInit() {
    using namespace bettertools::events;

    m_swing = reinterpret_cast<SwingFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::LocalPlayerSwing));

    // A press that reaches a real interaction keeps the vanilla swing; the
    // pending whiff swing is dropped so the arm never swings twice.
    bus().subscribe<GameModeActionEvent>([](auto& event) {
        auto* self = AirSwingModule::instance();
        if (!self) return;
        switch (event.action) {
            case GameModeAction::Attack:
            case GameModeAction::StartDestroyBlock:
            case GameModeAction::UseItemAsAttack:
            case GameModeAction::Interact:
                self->onInteracted();
                break;
            default:
                break;
        }
    });

    bus().subscribe<ScreenStateEvent>([](auto& event) {
        auto* self = AirSwingModule::instance();
        if (!self) return;
        self->onScreen(event.phase == ScreenPhase::Opened);
    });

    // The swing itself runs on the game thread at the end of a render frame
    // (Module::onFrame), ordered after the game processed that frame's
    // input, so delay 0 costs at most one frame instead of one 20 Hz tick.
    tryHookAttackButton();
}

void AirSwingModule::onEnable() {
    clearPending();
}

void AirSwingModule::onDisable() {
    clearPending();
    // onFrame stops with the module — clear the diagnostics line here.
    pl::modmenu::submitDrawCommands(moduleId, std::vector<pl::modmenu::DrawCommand>{});
}

void AirSwingModule::onFrame() {
    if (!enabled) return;
    // The attack-button hook needs libinbuiltmods.so, which the launcher
    // loads lazily with the PojavControls mod — keep trying until it is up.
    static int retryCounter = 0;
    if (!g_origSendMouseButton && ++retryCounter >= 60) {
        retryCounter = 0;
        tryHookAttackButton();
    }
    onTick(nowNs());

    // Temporary diagnostics line: where each press came from, so a test
    // recording can tell an attack-button swing from anything else.
    static const char* const kLastNames[] = {"-", "BTN", "WLD", "MOUSE", "TAP"};
    const int last = g_diagLast.load(std::memory_order_relaxed);
    char hud[192];
    std::snprintf(hud, sizeof hud, "AS hook:%s btn:%u wrld:%u mouse:%u tap:%u last:%s",
                  g_origSendMouseButton ? "Y" : "N",
                  g_diagBtnArm.load(std::memory_order_relaxed),
                  g_diagWorldSkip.load(std::memory_order_relaxed),
                  g_diagMouseArm.load(std::memory_order_relaxed),
                  g_diagTapArm.load(std::memory_order_relaxed),
                  (last >= 1 && last <= 4) ? kLastNames[last] : "-");
    static std::string lastHud;
    if (lastHud != hud) {
        lastHud = hud;
        const auto surface = pl::modmenu::getHudSurfaceSize();
        pl::modmenu::DrawCommand text{};
        text.type = pl::modmenu::DrawCommandType::Text;
        text.x = surface.width > 0.f ? surface.width * 0.26f : 240.f;
        text.y = surface.height > 0.f ? surface.height * 0.30f : 320.f;
        text.w = -1.f;
        text.size = 26.f;
        text.color = 0xFFFFE040u;
        text.text = hud;
        std::vector<pl::modmenu::DrawCommand> cmds;
        cmds.push_back(std::move(text));
        pl::modmenu::submitDrawCommands(moduleId, cmds);
    }
}

bool AirSwingModule::onMouseEvent(int button, bool isDown) {
    // Button 1 is the attack button (left click / touch attack), matching
    // the convention the launcher input bridge already uses.
    if (!enabled || button != 1 || !isDown) return false;
    // The launcher may mirror the same press into a mouse event. When a
    // fresh stack-checked verdict exists it already decided — button: armed
    // by the hook, world gesture: deliberately ignored — so don't arm again.
    const auto verdictAt = g_originVerdictNs.load(std::memory_order_acquire);
    if (verdictAt != 0 && nowNs() - verdictAt < 100'000'000) return false;
    g_diagMouseArm.fetch_add(1, std::memory_order_relaxed);
    g_diagLast.store(3, std::memory_order_relaxed);
    onPress(nowNs());
    return false;
}

bool AirSwingModule::onTouchEvent(int action, int pointerId, float x, float y) {
    // World taps are not attack presses by default (see airTap); the
    // on-screen attack button is handled by the synthetic-mouse hook.
    if (!enabled || !airTap) return false;

    auto findSlot = [this](int id) -> TouchTrack* {
        for (auto& track : m_touch)
            if (track.active && track.pointerId == id) return &track;
        return nullptr;
    };

    if (action == kActionDown || action == kActionPointerDown) {
        TouchTrack* slot = findSlot(pointerId);
        if (!slot) {
            for (auto& track : m_touch) {
                if (!track.active) {
                    slot = &track;
                    break;
                }
            }
        }
        if (!slot) return false;
        slot->active = true;
        slot->pointerId = pointerId;
        slot->startX = slot->lastX = x;
        slot->startY = slot->lastY = y;
        slot->startNs = nowNs();
        // Taken before the game sees this finger, so it reflects only the
        // other fingers currently held (e.g. walking on the dpad).
        slot->flagsAtDown = snapshotMoveFlags();
        return false;
    }

    if (action == kActionMove) {
        if (auto* slot = findSlot(pointerId)) {
            slot->lastX = x;
            slot->lastY = y;
        }
        return false;
    }

    if (action == kActionCancel) {
        if (auto* slot = findSlot(pointerId)) *slot = TouchTrack{};
        return false;
    }

    if (action == kActionUp || action == kActionPointerUp) {
        TouchTrack* slot = findSlot(pointerId);
        if (!slot) return false;
        const TouchTrack tap = *slot;
        *slot = TouchTrack{};

        const auto now = nowNs();
        const float dx = tap.lastX - tap.startX;
        const float dy = tap.lastY - tap.startY;
        if (now - tap.startNs > kTapMaxNs) return false;              // held, not tapped
        if (dx * dx + dy * dy > kTapMaxDriftPx * kTapMaxDriftPx) return false;  // camera drag

        // If a control bit this finger could own changed while it was down,
        // the tap pressed a HUD button (jump / dpad / sneak / sprint).
        // A finger held on the dpad by the *other* hand leaves the flags
        // unchanged, so walking while tapping the world still swings.
        if ((snapshotMoveFlags() ^ tap.flagsAtDown) & kControlFlagMask) return false;

        // Bottom-center strip = hotbar: switching items is not an attack.
        const auto surface = pl::modmenu::getHudSurfaceSize();
        if (surface.height > 0.f && tap.startY >= surface.height * kHotbarTop &&
            tap.startX >= surface.width * kHotbarLeft &&
            tap.startX <= surface.width * kHotbarRight) {
            return false;
        }

        g_diagTapArm.fetch_add(1, std::memory_order_relaxed);
        g_diagLast.store(4, std::memory_order_relaxed);
        onPress(now);
        return false;
    }

    return false;
}

void AirSwingModule::onPress(std::int64_t nowNs) {
    // A tap that landed on a UI element is not an attack press.
    if (m_screenDepth.load(std::memory_order_relaxed) > 0) return;
    m_interacted.store(false, std::memory_order_relaxed);
    m_pressAtNs.store(nowNs, std::memory_order_release);
}

void AirSwingModule::onInteracted() {
    // Only meaningful while a press is pending; stale flags from unrelated
    // game actions are ignored.
    if (m_pressAtNs.load(std::memory_order_acquire) == 0) return;
    m_interacted.store(true, std::memory_order_release);
}

void AirSwingModule::onScreen(bool opened) {
    const int depth = m_screenDepth.load(std::memory_order_relaxed);
    m_screenDepth.store(opened ? depth + 1 : (depth > 0 ? depth - 1 : 0),
                        std::memory_order_relaxed);
    // A screen opened after the press means the tap went to UI, not air.
    if (opened) clearPending();
}

void AirSwingModule::onTick(std::int64_t now) {
    const std::int64_t pressAt = m_pressAtNs.load(std::memory_order_acquire);
    if (pressAt == 0) return;

    if (m_screenDepth.load(std::memory_order_relaxed) > 0) {
        clearPending();
        return;
    }
    if (m_interacted.load(std::memory_order_acquire)) {
        clearPending();
        return;
    }

    const auto delayNs = static_cast<std::int64_t>(delayMs) * 1000000;
    if (now - pressAt < delayNs) return;

    // Consume the press so one tap can never produce more than one swing,
    // even if frames or presses race.
    std::int64_t expected = pressAt;
    if (!m_pressAtNs.compare_exchange_strong(expected, 0, std::memory_order_acq_rel)) return;

    // Re-check after consuming: an interaction may have landed between the
    // age check and the swap, in which case the game already swung.
    if (m_interacted.load(std::memory_order_acquire)) return;
    if (!m_swing) return;

    auto* instance = bettertools::sdk::ClientInstance::current();
    auto* player = instance ? instance->localPlayer() : nullptr;
    if (!player) return;  // world gone; the press was consumed, nothing to swing

    m_swing(reinterpret_cast<void*>(player), kAttackSwingSource, false);
}

void AirSwingModule::clearPending() {
    m_pressAtNs.store(0, std::memory_order_relaxed);
    m_interacted.store(false, std::memory_order_relaxed);
}

void AirSwingModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    if (j.contains("delayMs") && j["delayMs"].is_number_integer()) {
        delayMs = std::clamp(j["delayMs"].get<int>(), 0, 200);
    }
    if (j.contains("airTap") && j["airTap"].is_boolean()) {
        airTap = j["airTap"].get<bool>();
    }
}

void AirSwingModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["delayMs"] = delayMs;
    j["airTap"] = airTap;
}
