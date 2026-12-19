#include "autoattack.hpp"

#include "../ModuleRegistry.hpp"
#include <bettertools/events/ClientInstanceUpdateEvent.hpp>
#include <bettertools/events/EventBus.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <bettertools/sdk/world/Actor.hpp>
#include <bettertools/sdk/world/HitResult.hpp>
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <random>
#include <utility>

namespace {
using bettertools::sdk::Actor;
using bettertools::sdk::Vec3;
using AttackFn = bool (*)(void*, void*, bool, const void*);
using HitResultGetEntityFn = Actor* (*)(void*);
AttackFn gameModeAttack = nullptr;
HitResultGetEntityFn hitResultGetEntity = nullptr;

int safeCps(int cps) { return std::clamp(cps, 1, 30); }
std::mt19937& rng() {
    static std::mt19937 engine(std::random_device{}());
    return engine;
}
}

AutoAttackModule::AutoAttackModule()
    : Module("Auto Attack", "Automatically attacks the living entity currently under your crosshair at a configurable CPS rate.") {}

void AutoAttackModule::onInit() {
    gameModeAttack = reinterpret_cast<AttackFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::GameModeAttack));
    hitResultGetEntity = reinterpret_cast<HitResultGetEntityFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::HitResultGetEntity));
    bettertools::events::bus().subscribe<bettertools::events::ClientInstanceUpdateEvent>(
        [](auto& event) {
            auto* module = static_cast<AutoAttackModule*>(
                ModuleRegistry::get().find("bettertools.Auto Attack"));
            if (module && module->enabled && event.clientInstance)
                module->onClientUpdate(event.clientInstance);
        });
}

void AutoAttackModule::onEnable() {
    m_nextAttack = std::chrono::steady_clock::now();
}

void AutoAttackModule::onDisable() {
    m_nextAttack = {};
}

void AutoAttackModule::onClientUpdate(void* clientInstance) {
    if (!enabled || !clientInstance || !gameModeAttack || !hitResultGetEntity) return;
    auto* client = static_cast<bettertools::sdk::ClientInstance*>(clientInstance);
    auto* player = client->localPlayer();
    if (!player) return;

    auto* level = player->level();
    auto* hit = level ? level->storedHitResult() : nullptr;
    if (!hit || hit->type() != 1) return; // Only attack a currently selected entity.
    Actor* target = hitResultGetEntity(hit);
    if (!target || target == player) return;
    // Avoid invoking GameMode::attack for non-living selections.
    if (!target->hasCategory(bettertools::sdk::offsets::ActorCategories::IsPlayer) &&
        !target->hasCategory(bettertools::sdk::offsets::ActorCategories::IsMob)) return;

    const auto now = std::chrono::steady_clock::now();
    if (m_nextAttack != std::chrono::steady_clock::time_point{} && now < m_nextAttack) return;

    const int low = safeCps(std::min(minCps, maxCps));
    const int high = safeCps(std::max(minCps, maxCps));
    const int cps = std::uniform_int_distribution<int>(low, high)(rng());
    const auto interval = std::chrono::milliseconds(std::max(1, 1000 / cps));
    m_nextAttack = now + interval;

    // GameMode's normal attack path preserves vanilla reach, cooldown, and
    // server validation. Hit position is the native hit result's impact point.
    auto* hitPosition = &hit->position();
    void* gameMode = bettertools::sdk::field<void*>(
        player, bettertools::sdk::offsets::Player::mGameMode);
    if (!gameMode || reinterpret_cast<std::uintptr_t>(gameMode) < 0x1000) return;
    gameModeAttack(gameMode, target, true, hitPosition);
}

void AutoAttackModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    try { if (j.contains("minCps")) minCps = safeCps(j["minCps"].get<int>()); } catch (...) {}
    try { if (j.contains("maxCps")) maxCps = safeCps(j["maxCps"].get<int>()); } catch (...) {}
    if (minCps > maxCps) std::swap(minCps, maxCps);
}

void AutoAttackModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["minCps"] = safeCps(std::min(minCps, maxCps));
    j["maxCps"] = safeCps(std::max(minCps, maxCps));
}
