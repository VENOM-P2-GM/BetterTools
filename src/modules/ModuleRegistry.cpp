#include "ModuleRegistry.hpp"
#include "hud/armorhud.hpp"
#include "hud/inventoryhud.hpp"
#include "hud/crosshair.hpp"
#include "visual/hitbox.hpp"
#include "visual/hitrange.hpp"
#include "visual/blockoutline.hpp"
#include "misc/hitsound.hpp"
#include "misc/commandhotkey.hpp"
#include "player/airswing.hpp"
#include "visual/wings.hpp"
#include "visual/jumpcircle.hpp"
#include "visual/damagecircle.hpp"

ModuleRegistry& ModuleRegistry::get() {
    static ModuleRegistry registry;
    return registry;
}

Module* ModuleRegistry::find(std::string_view id) const {
    const auto it = mById.find(id);
    return it == mById.end() ? nullptr : it->second;
}

const std::vector<Module*>& ModuleRegistry::modules() const {
    return mView;
}

void ModuleRegistry::initialize() {
    if (mInitialized) return;
    for (auto* module : mView) module->onInit();
    mInitialized = true;
}

void ModuleRegistry::onFrame() {
    for (auto* module : mView) if (module->enabled) module->onFrame();
}

bool ModuleRegistry::onMouseEvent(int button, bool isDown) {
    bool consumed = false;
    for (auto* module : mView) if (module->onMouseEvent(button, isDown)) consumed = true;
    return consumed;
}

bool ModuleRegistry::onKeyEvent(int key, bool isDown) {
    bool consumed = false;
    for (auto* module : mView) if (module->onKeyEvent(key, isDown)) consumed = true;
    return consumed;
}

bool ModuleRegistry::onTouchEvent(int action, int pointerId, float x, float y) {
    bool consumed = false;
    for (auto* module : mView) if (module->onTouchEvent(action, pointerId, x, y)) consumed = true;
    return consumed;
}

void ModuleRegistry::setKeybindBlocked(bool blocked) {
    mKeybindBlocked = blocked;
}

bool ModuleRegistry::keybindBlocked() const {
    return mKeybindBlocked;
}

void registerAllModules() {
    auto& registry = ModuleRegistry::get();
    if (!registry.modules().empty()) return;
    registry.emplace<ArmorHudModule>();
    registry.emplace<InventoryHudModule>();
    registry.emplace<CrosshairModule>();
    registry.emplace<HitboxModule>();
    registry.emplace<HitRangeModule>();
    registry.emplace<BlockOutlineModule>();
    registry.emplace<HitSoundModule>();
    registry.emplace<CommandHotkeyModule>();
    registry.emplace<AirSwingModule>();
    registry.emplace<WingsModule>();
    registry.emplace<JumpCircleModule>();
    registry.emplace<DamageCircleModule>();
}
