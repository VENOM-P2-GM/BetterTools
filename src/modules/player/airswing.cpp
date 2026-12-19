#include "airswing.hpp"

#include <bettertools/events/EventBus.hpp>
#include <bettertools/events/GameModeActionEvent.hpp>
#include <bettertools/events/LocalPlayerTickEvent.hpp>
#include <bettertools/events/ScreenStateEvent.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/world/Actor.hpp>

#include <algorithm>
#include <chrono>

AirSwingModule* AirSwingModule::s_instance = nullptr;

namespace {

std::int64_t nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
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

    // The swing itself runs on the game thread, right after the tick, so it
    // is ordered with the game's own animation updates.
    bus().subscribe<LocalPlayerTickEvent>([](auto& event) {
        auto* self = AirSwingModule::instance();
        if (!self || !self->enabled) return;
        self->onTick(event.player, nowNs());
    });
}

void AirSwingModule::onEnable() {
    clearPending();
}

void AirSwingModule::onDisable() {
    clearPending();
}

bool AirSwingModule::onMouseEvent(int button, bool isDown) {
    // Button 1 is the attack button (left click / touch attack), matching
    // the convention the launcher input bridge already uses.
    if (!enabled || button != 1 || !isDown) return false;
    onPress(nowNs());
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

void AirSwingModule::onTick(bettertools::sdk::Player* player, std::int64_t now) {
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
    // even if ticks or presses race.
    std::int64_t expected = pressAt;
    if (!m_pressAtNs.compare_exchange_strong(expected, 0, std::memory_order_acq_rel)) return;

    // Re-check after consuming: an interaction may have landed between the
    // age check and the swap, in which case the game already swung.
    if (m_interacted.load(std::memory_order_acquire)) return;
    if (!m_swing || !player) return;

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
}

void AirSwingModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["delayMs"] = delayMs;
}
