#include "paperdoll.hpp"

#include "core/memory/Hooks.hpp"
#include <bettertools/events/AttackEvent.hpp>
#include <bettertools/events/EventBus.hpp>
#include <bettertools/events/ScreenStateEvent.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <pl/ModMenu.hpp>
#include <pl/Logger.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace {

constexpr const char* MinecraftLibrary = "libminecraftpe.so";
constexpr float KeepAliveSeconds = 1.0f;
constexpr std::int64_t CombatWindowMs = 5000;
constexpr float AutoSpinDegPerMs = 0.09f; // ~90 deg/sec

// PaperDollRenderer::render — discovered at 0x7fdb5fc in the current
// libminecraftpe.so via the relocation-aware vtable scan (v9).  The vtable
// lives at 0x139c0e80 and the render slot is index 6.  The function takes
// (this, arg1, arg2); we hook it via a byte signature so the address is
// resolved position-independently at runtime.
using PaperDollRendererRenderFn = void (*)(void*, void*, void*);
using ScreenViewRenderFn = void (*)(void*, void*);

PaperDollRendererRenderFn paperDollRendererOriginal = nullptr;
bettertools::hooks::Handle paperDollRendererHook = nullptr;
ScreenViewRenderFn screenViewRenderOriginal = nullptr;
bettertools::hooks::Handle screenViewRenderHook = nullptr;
std::atomic<PaperDollModule*> g_instance{nullptr};

// Cached arguments from the most recent PaperDollRenderer::render call so we
// can also draw the Paper Doll on top of chest / ender chest / shulker box
// screens via the ScreenViewRender detour.
std::atomic<void*> g_lastRenderer{nullptr};
std::atomic<void*> g_lastArg1{nullptr};
std::atomic<void*> g_lastArg2{nullptr};
thread_local bool g_inContainerOverlay = false;

std::int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void paperDollRendererDetour(void* self, void* arg1, void* arg2) {
    pl::log::Logger::getOrCreate("BetterTools").info(
        "[PaperDoll] paperDollRendererDetour called: self=0x{:X} arg1=0x{:X} arg2=0x{:X}",
        reinterpret_cast<std::uintptr_t>(self),
        reinterpret_cast<std::uintptr_t>(arg1),
        reinterpret_cast<std::uintptr_t>(arg2));
    if (!g_inContainerOverlay && self) {
        g_lastRenderer.store(self, std::memory_order_release);
        g_lastArg1.store(arg1, std::memory_order_release);
        g_lastArg2.store(arg2, std::memory_order_release);
    }

    PaperDollModule::ControlState state{};
    auto* mod = g_instance.load(std::memory_order_acquire);
    if (mod) {
        pl::log::Logger::getOrCreate("BetterTools").info(
            "[PaperDoll] beforeRender: enabled={} mode={}",
            mod->enabled, static_cast<int>(mod->mode()));
    }
    if (mod && !mod->beforeRender(self, nullptr, state)) {
        pl::log::Logger::getOrCreate("BetterTools").info(
            "[PaperDoll] beforeRender returned false — skipping render");
        return;
    }
    if (paperDollRendererOriginal) {
        paperDollRendererOriginal(self, arg1, arg2);
    } else {
        pl::log::Logger::getOrCreate("BetterTools").error(
            "[PaperDoll] paperDollRendererOriginal is null — render skipped!");
    }
    if (mod) {
        mod->afterRender(nullptr, state);
    }
}

void screenViewRenderDetour(void* screenView, void* uiRenderContext) {
    pl::log::Logger::getOrCreate("BetterTools").info(
        "[PaperDoll] screenViewRenderDetour called: sv=0x{:X} ctx=0x{:X}",
        reinterpret_cast<std::uintptr_t>(screenView),
        reinterpret_cast<std::uintptr_t>(uiRenderContext));
    if (screenViewRenderOriginal) {
        screenViewRenderOriginal(screenView, uiRenderContext);
    }
    if (g_inContainerOverlay || !uiRenderContext || !paperDollRendererOriginal) {
        return;
    }
    auto* mod = g_instance.load(std::memory_order_acquire);
    if (!mod || !mod->enabled || !mod->inContainer() || mod->hideInContainer()) {
        return;
    }
    void* renderer = g_lastRenderer.load(std::memory_order_acquire);
    void* arg1 = g_lastArg1.load(std::memory_order_acquire);
    void* arg2 = g_lastArg2.load(std::memory_order_acquire);
    if (!renderer) {
        return;
    }
    g_inContainerOverlay = true;
    paperDollRendererDetour(renderer, arg1, arg2);
    g_inContainerOverlay = false;
}

void installHook() {
    if (!paperDollRendererHook) {
        const std::uintptr_t target = bettertools::memory::resolve(
            bettertools::memory::SignatureId::PaperDollRendererRender);
        pl::log::Logger::getOrCreate("BetterTools").info(
            "[PaperDoll] resolve(PaperDollRendererRender) = 0x{:X}", target);
        if (target) {
            // Verify the vtable at runtime: read slot 6 from vtable @ 0x139c0e80
            // Base address = target - 0x7fdb5fc (file offset of the function)
            const std::uintptr_t base = target - 0x7fdb5fc;
            const std::uintptr_t vtableAddr = base + 0x139c0e80;
            void* vtableSlot6 = nullptr;
            std::memcpy(&vtableSlot6, reinterpret_cast<void*>(vtableAddr + 6 * 8), sizeof(void*));
            pl::log::Logger::getOrCreate("BetterTools").info(
                "[PaperDoll] vtable @ 0x{:X} slot 6 = 0x{:X} (target = 0x{:X})",
                vtableAddr, reinterpret_cast<std::uintptr_t>(vtableSlot6), target);
            paperDollRendererHook = bettertools::hooks::install(
                reinterpret_cast<void*>(target),
                reinterpret_cast<void*>(paperDollRendererDetour),
                reinterpret_cast<void**>(&paperDollRendererOriginal));
            pl::log::Logger::getOrCreate("BetterTools").info(
                "[PaperDoll] paperDollRendererHook installed = {}",
                paperDollRendererHook != nullptr);
        }
    }
    if (!screenViewRenderHook) {
        const std::uintptr_t target = bettertools::memory::resolve(
            bettertools::memory::SignatureId::ScreenViewRender);
        pl::log::Logger::getOrCreate("BetterTools").info(
            "[PaperDoll] resolve(ScreenViewRender) = 0x{:X}", target);
        if (target) {
            screenViewRenderHook = bettertools::hooks::install(
                reinterpret_cast<void*>(target),
                reinterpret_cast<void*>(screenViewRenderDetour),
                reinterpret_cast<void**>(&screenViewRenderOriginal));
            pl::log::Logger::getOrCreate("BetterTools").info(
                "[PaperDoll] screenViewRenderHook installed = {}",
                screenViewRenderHook != nullptr);
        }
    }
}

bool parseBool(std::string_view value) {
    return value == "1" || value == "true" || value == "True";
}

float parseFloat(std::string_view value, float fallback) {
    std::string s(value);
    char* end = nullptr;
    float v = std::strtof(s.c_str(), &end);
    return (end != s.c_str() && std::isfinite(v)) ? v : fallback;
}

int parseInt(std::string_view value, int fallback) {
    std::string s(value);
    char* end = nullptr;
    long v = std::strtol(s.c_str(), &end, 10);
    return (end != s.c_str()) ? static_cast<int>(v) : fallback;
}

} // namespace

PaperDollModule::PaperDollModule()
    : Module("Paper Doll", "Customize the HUD paper doll visibility, position, scale, and rotation") {
    g_instance.store(this, std::memory_order_release);
}

PaperDollModule::~PaperDollModule() {
    PaperDollModule* expected = this;
    g_instance.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
}

void PaperDollModule::onInit() {
    installHook();

    bettertools::events::bus().subscribe<bettertools::events::ScreenStateEvent>([
        this](const bettertools::events::ScreenStateEvent& event) {
            onScreenStateChanged(event.phase == bettertools::events::ScreenPhase::Opened);
        });

    bettertools::events::bus().subscribe<bettertools::events::AttackEvent>(
        [this](const bettertools::events::AttackEvent&) {
            notifyCombatActivity();
        });
}

void PaperDollModule::onDisable() {
    pl::modmenu::submitHudEditorElements(moduleId, {});
}

void PaperDollModule::onFrame() {
    pl::log::Logger::getOrCreate("BetterTools").info(
        "[PaperDoll] onFrame: enabled={} mode={}",
        enabled, static_cast<int>(mode()));
    if (!enabled) return;
    const float sc = scale();
    pl::modmenu::HudEditorElement element;
    element.elementId = "paper_doll";
    element.displayName = "Paper Doll";
    element.positionKeyX = "hudPosX";
    element.positionKeyY = "hudPosY";
    element.x = hudPosX();
    element.y = hudPosY();
    element.width = std::max(24.0f, 48.0f * sc);
    element.height = std::max(32.0f, 64.0f * sc);
    std::vector<pl::modmenu::HudEditorElement> elements;
    elements.push_back(std::move(element));
    pl::modmenu::submitHudEditorElements(moduleId, elements);
}

void PaperDollModule::setHudPos(float x, float y) {
    m_hudPosX.store(std::clamp(x, 0.0f, 4000.0f), std::memory_order_relaxed);
    m_hudPosY.store(std::clamp(y, 0.0f, 4000.0f), std::memory_order_relaxed);
    m_useHudPos.store(true, std::memory_order_relaxed);
}

void PaperDollModule::setOffset(float x, float y) {
    m_offsetX.store(std::clamp(x, -400.0f, 400.0f), std::memory_order_relaxed);
    m_offsetY.store(std::clamp(y, -400.0f, 400.0f), std::memory_order_relaxed);
}

void PaperDollModule::setScale(float s) {
    m_scale.store(std::clamp(s, 0.25f, 3.0f), std::memory_order_relaxed);
}

void PaperDollModule::setRotation(float deg) {
    m_rotation.store(std::clamp(deg, -180.0f, 180.0f), std::memory_order_relaxed);
}

float PaperDollModule::effectiveRotationDegrees() const {
    float deg = rotation();
    if (autoSpin()) {
        deg = std::fmod(deg + static_cast<float>(nowMs()) * AutoSpinDegPerMs, 360.0f);
    }
    return deg;
}

void PaperDollModule::notifyCombatActivity() {
    m_lastCombatMs.store(nowMs(), std::memory_order_relaxed);
}

void PaperDollModule::onScreenStateChanged(bool opened) {
    if (opened) {
        m_screenDepth.fetch_add(1, std::memory_order_relaxed);
    } else {
        int cur = m_screenDepth.load(std::memory_order_relaxed);
        while (cur > 0 && !m_screenDepth.compare_exchange_weak(cur, cur - 1, std::memory_order_relaxed)) {
        }
    }
}

bool PaperDollModule::isCombatActive() const {
    const auto last = m_lastCombatMs.load(std::memory_order_relaxed);
    return last > 0 && (nowMs() - last) <= CombatWindowMs;
}

bool PaperDollModule::onMenuConfigChanged(std::string_view key, std::string_view value) {
    if (key == "hudPosX") {
        setHudPos(parseFloat(value, hudPosX()), hudPosY());
        return true;
    }
    if (key == "hudPosY") {
        setHudPos(hudPosX(), parseFloat(value, hudPosY()));
        return true;
    }
    if (key == "alwaysVisible") {
        setAlwaysVisible(parseBool(value));
        return true;
    }
    if (key == "mode") {
        int m = std::clamp(parseInt(value, 0), 0, 2);
        setMode(static_cast<VisibilityMode>(m));
        return true;
    }
    if (key == "offsetX") {
        setOffset(parseFloat(value, offsetX()), offsetY());
        return true;
    }
    if (key == "offsetY") {
        setOffset(offsetX(), parseFloat(value, offsetY()));
        return true;
    }
    if (key == "scale") {
        setScale(parseFloat(value, scale()));
        return true;
    }
    if (key == "rotation") {
        setRotation(parseFloat(value, rotation()));
        return true;
    }
    if (key == "autoSpin") {
        setAutoSpin(parseBool(value));
        return true;
    }
    if (key == "hideInContainer") {
        setHideInContainer(parseBool(value));
        return true;
    }
    return false;
}

void PaperDollModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    if (j.contains("mode")) {
        int m = std::clamp(j["mode"].get<int>(), 0, 2);
        setMode(static_cast<VisibilityMode>(m));
    } else if (j.contains("alwaysVisible")) {
        setAlwaysVisible(j["alwaysVisible"].get<bool>());
    }
    if (j.contains("hudPosX") || j.contains("hudPosY")) {
        float x = j.contains("hudPosX") ? j["hudPosX"].get<float>() : hudPosX();
        float y = j.contains("hudPosY") ? j["hudPosY"].get<float>() : hudPosY();
        setHudPos(x, y);
    }
    if (j.contains("offsetX") || j.contains("offsetY")) {
        float x = j.contains("offsetX") ? j["offsetX"].get<float>() : offsetX();
        float y = j.contains("offsetY") ? j["offsetY"].get<float>() : offsetY();
        setOffset(x, y);
    }
    if (j.contains("scale")) {
        setScale(j["scale"].get<float>());
    }
    if (j.contains("rotation")) {
        setRotation(j["rotation"].get<float>());
    }
    if (j.contains("autoSpin")) {
        setAutoSpin(j["autoSpin"].get<bool>());
    }
    if (j.contains("hideInContainer")) {
        setHideInContainer(j["hideInContainer"].get<bool>());
    }
}

void PaperDollModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["hudPosX"] = hudPosX();
    j["hudPosY"] = hudPosY();
    j["mode"] = static_cast<int>(mode());
    j["alwaysVisible"] = alwaysVisible();
    j["offsetX"] = offsetX();
    j["offsetY"] = offsetY();
    j["scale"] = scale();
    j["rotation"] = rotation();
    j["autoSpin"] = autoSpin();
    j["hideInContainer"] = hideInContainer();
}

void PaperDollModule::beforeRender(void* renderer) const {
    ControlState unused{};
    beforeRender(renderer, nullptr, unused);
}

bool PaperDollModule::beforeRender(void* renderer, void* control, ControlState& state) const {
    if (!renderer || !enabled) return true;

    if (hiddenByScreen()) {
        return false;
    }

    const auto currentMode = mode();
    if (currentMode == VisibilityMode::CombatOnly && !isCombatActive()) {
        // Skip the render entirely when combat-only mode is active and no
        // combat has been detected recently.  (The old build used a
        // mTimeRemaining field on HudPlayerRenderer to control visibility;
        // PaperDollRenderer does not expose an equivalent, so we gate the
        // render call directly.)
        return false;
    }

    if (control) {
        const bool useHud = m_useHudPos.load(std::memory_order_relaxed);
        const float ox = offsetX();
        const float oy = offsetY();
        if (useHud || ox != 0.0f || oy != 0.0f) {
            auto* pos = reinterpret_cast<float*>(
                static_cast<std::byte*>(control) + bettertools::sdk::offsets::UIControl::mPosition);
            state.origPosX = pos[0];
            state.origPosY = pos[1];
            state.modifiedPos = true;
            if (useHud) {
                pos[0] = hudPosX() + ox;
                pos[1] = hudPosY() + oy;
            } else {
                pos[0] += ox;
                pos[1] += oy;
            }
        }

        const float sc = scale();
        if (sc != 1.0f) {
            auto* sz = reinterpret_cast<float*>(
                static_cast<std::byte*>(control) + bettertools::sdk::offsets::UIControl::mSize);
            state.origSizeX = sz[0];
            state.origSizeY = sz[1];
            state.modifiedSize = true;
            sz[0] *= sc;
            sz[1] *= sc;
        }
    }

    return true;
}

void PaperDollModule::afterRender(void* control, const ControlState& state) const {
    if (!control) return;
    if (state.modifiedPos) {
        auto* pos = reinterpret_cast<float*>(
            static_cast<std::byte*>(control) + bettertools::sdk::offsets::UIControl::mPosition);
        pos[0] = state.origPosX;
        pos[1] = state.origPosY;
    }
    if (state.modifiedSize) {
        auto* sz = reinterpret_cast<float*>(
            static_cast<std::byte*>(control) + bettertools::sdk::offsets::UIControl::mSize);
        sz[0] = state.origSizeX;
        sz[1] = state.origSizeY;
    }
}
