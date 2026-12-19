#include "aimassist.hpp"

#include "../../sdk/world/NearbyActors.hpp"
#include "../visual/HitboxGeometry.hpp"
#include "../ModuleRegistry.hpp"
#include <bettertools/sdk/input/EntityStorage.hpp>
#include <bettertools/sdk/world/ActorEquipment.hpp>
#include <bettertools/events/EventBus.hpp>
#include <bettertools/events/LocalPlayerTickEvent.hpp>
#include <bettertools/events/ClientInstanceUpdateEvent.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/world/Actor.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <initializer_list>
#include <string>
#include <random>

namespace {
using bettertools::sdk::Actor;
using bettertools::sdk::Vec2;
using bettertools::sdk::Vec3;
constexpr float kDegrees = 57.29577951308232f;
using ActorIsPlayerFn = bool (*)(void*);
ActorIsPlayerFn actorIsPlayer = nullptr;
using ApplyTurnDeltaFn = void (*)(void*, const Vec2*);
using GameModeAttackFn = bool (*)(void*, void*, bool, const void*);
GameModeAttackFn gameModeAttack = nullptr;
using IsSolidBlockingBlockFn = bool (*)(void*, const bettertools::sdk::BlockPos&);
ApplyTurnDeltaFn applyTurnDelta = nullptr;
IsSolidBlockingBlockFn isSolidBlockingBlock = nullptr;
using GetCarriedItemFn = void* (*)(void*);
using GetRawItemNameFn = std::string (*)(void*);
GetCarriedItemFn getCarriedItem = nullptr;
GetRawItemNameFn getRawItemName = nullptr;

bool holdingWeapon(void* player) {
    if (!player || !getCarriedItem || !getRawItemName) return false;
    void* stack = getCarriedItem(player);
    if (!stack || reinterpret_cast<std::uintptr_t>(stack) < 0x1000) return false;
    const std::string name = getRawItemName(stack);
    return name.find("_sword") != std::string::npos || name.find("_axe") != std::string::npos ||
           name.find("bow") != std::string::npos || name.find("crossbow") != std::string::npos ||
           name.find("trident") != std::string::npos || name.find("mace") != std::string::npos;
}

float wrapDegrees(float angle) {
    while (angle > 180.0f) angle -= 360.0f;
    while (angle < -180.0f) angle += 360.0f;
    return angle;
}
float squaredDistance(Vec3 a, Vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return x*x + y*y + z*z;
}
int parseRadio(const nlohmann::json& j, const char* key, int fallback, int maxIndex) {
    try {
        if (!j.contains(key)) return fallback;
        if (j[key].is_number_integer()) return std::clamp(j[key].get<int>(), 0, maxIndex);
        if (j[key].is_string()) {
            const auto value = j[key].get<std::string>();
            const auto end = value.find(',');
            const auto selected = value.substr(0, end);
            try { return std::clamp(std::stoi(selected), 0, maxIndex); } catch (...) {}
            const char* const* labels = nullptr;
            static const char* targetModes[]{"Players", "Mobs", "Both"};
            static const char* points[]{"Head", "Chest", "Center", "Nearest Point"};
            static const char* selections[]{"Closest", "Crosshair", "Priority"};
            if (std::string_view(key) == "targetMode") labels = targetModes;
            else if (std::string_view(key) == "aimPoint") labels = points;
            else if (std::string_view(key) == "targetSelection") labels = selections;
            if (labels) for (int i = 0; i <= maxIndex; ++i) if (selected == labels[i]) return i;
        }
    } catch (...) {}
    return fallback;
}
std::mt19937& attackRng() {
    static std::mt19937 engine(std::random_device{}());
    return engine;
}

std::string radioValue(int index, std::initializer_list<const char*> labels) {
    std::string value = std::to_string(index);
    for (const char* label : labels) { value += ','; value += label; }
    return value;
}
}

AimAssistModule::AimAssistModule()
    : Module("Aim Assist", "Gently guides your view toward nearby actors inside the configured field of view.") {}

void AimAssistModule::onInit() {
    bettertools::sdk::NearbyActors::initialize();
    actorIsPlayer = reinterpret_cast<ActorIsPlayerFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::ActorIsPlayer));
    applyTurnDelta = reinterpret_cast<ApplyTurnDeltaFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::LocalPlayerApplyTurnDelta));
    gameModeAttack = reinterpret_cast<GameModeAttackFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::GameModeAttackInternal));
    isSolidBlockingBlock = reinterpret_cast<IsSolidBlockingBlockFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::BlockSourceIsSolidBlockingBlock));
    getCarriedItem = reinterpret_cast<GetCarriedItemFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::PlayerGetCarriedItem));
    getRawItemName = reinterpret_cast<GetRawItemNameFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::ItemStackBaseGetRawNameId));
    bettertools::events::bus().subscribe<bettertools::events::LocalPlayerTickEvent>(
        [](auto& event) {
            auto* module = static_cast<AimAssistModule*>(
                ModuleRegistry::get().find("bettertools.Aim Assist"));
            if (module && module->enabled) module->onLocalPlayerTick(event.player);
        });
    bettertools::events::bus().subscribe<bettertools::events::ClientInstanceUpdateEvent>(
        [](auto& event) {
            auto* module = static_cast<AimAssistModule*>(
                ModuleRegistry::get().find("bettertools.Aim Assist"));
            if (!module || !module->enabled || !event.clientInstance) return;
            auto* player = event.clientInstance->localPlayer();
            if (player) module->onClientUpdate(player);
        });
}

void AimAssistModule::onEnable() {
    m_nextAttack = std::chrono::steady_clock::now();
    m_hasTarget = false;
    m_targetToAttack = nullptr;
}

void AimAssistModule::onDisable() {
    m_hasTarget = false;
    m_targetToAttack = nullptr;
    m_nextAttack = {};
}

void AimAssistModule::onLocalPlayerTick(void* playerPtr) {
    m_hasTarget = false;
    m_targetToAttack = nullptr;
    m_trackedPlayer = playerPtr;
    if (!enabled || !playerPtr) return;
    auto* player = static_cast<Actor*>(playerPtr);
    if (weaponOnly && !holdingWeapon(playerPtr)) return;
    const float safeRange = std::isfinite(range) ? std::clamp(range, 2.0f, 32.0f) : 6.0f;
    const float safeFov = std::isfinite(fov) ? std::clamp(fov, 5.0f, 360.0f) : 30.0f;
    const Vec3 origin = player->position();
    const Vec2 current = player->rotation();
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
        !std::isfinite(current.x) || !std::isfinite(current.y)) return;

    Actor* target = nullptr;
    Vec3 selectedPoint{};
    float bestScore = std::numeric_limits<float>::max();
    bettertools::sdk::NearbyActors actors(player, {safeRange, safeRange, safeRange}, 1);
    for (const auto& entry : actors.entries()) {
        Actor* candidate = entry.actor;
        if (!candidate || candidate == player) continue;
        // Player and mob are separate actor categories in Bedrock. Do not
        // require the mob bit before checking ActorIsPlayer, or player targets
        // are discarded before the player toggle can be applied.
        const bool isPlayer = (actorIsPlayer && actorIsPlayer(candidate)) || candidate->hasCategory(1);
        const bool isMob = candidate->hasCategory(2);
        const bool modeAllows = targetMode == 2 || (targetMode == 0 && isPlayer) || (targetMode == 1 && isMob && !isPlayer);
        if ((!isPlayer && !isMob) || !modeAllows || (isPlayer && !targetPlayers) || (isMob && !isPlayer && !targetMobs)) continue;
        const Vec3 position = candidate->position();
        const auto box = candidate->bounds();
        if (!std::isfinite(box.min.x) || !std::isfinite(box.min.y) || !std::isfinite(box.min.z) ||
            !std::isfinite(box.max.x) || !std::isfinite(box.max.y) || !std::isfinite(box.max.z) ||
            box.max.x <= box.min.x || box.max.y <= box.min.y || box.max.z <= box.min.z) continue;
        float targetY = (box.min.y + box.max.y) * 0.5f;
        if (aimPoint == 0) targetY = box.min.y + (box.max.y - box.min.y) * 0.88f; // Head
        else if (aimPoint == 1) targetY = box.min.y + (box.max.y - box.min.y) * 0.70f; // Chest
        else if (aimPoint == 3) targetY = std::clamp(origin.y + 1.62f, box.min.y, box.max.y); // Nearest height
        const float tx = aimPoint == 3 ? std::clamp(origin.x, box.min.x, box.max.x) : (box.min.x + box.max.x) * 0.5f;
        const float tz = aimPoint == 3 ? std::clamp(origin.z, box.min.z, box.max.z) : (box.min.z + box.max.z) * 0.5f;
        const Vec3 point{tx, targetY, tz};
        if (visibilityCheck) {
            auto* dimension = player->dimension();
            auto* region = dimension ? dimension->blockSource() : nullptr;
            if (!region || !isSolidBlockingBlock) continue; // Fail closed if LOS cannot be checked.
            if (bettertools::hitbox::occluded(
                    {origin.x, origin.y + 1.62f, origin.z}, point,
                    [&](const auto& block) { return isSolidBlockingBlock(region, block); })) continue;
        }
        if (!std::isfinite(position.x) || !std::isfinite(point.x) ||
            squaredDistance(origin, point) > safeRange * safeRange) continue;
        const float dx = point.x - origin.x;
        const float dy = point.y - origin.y;
        const float dz = point.z - origin.z;
        const float horizontal = std::sqrt(dx*dx + dz*dz);
        if (horizontal < 0.001f) continue;
        const float desiredYaw = std::atan2(-dx, dz) * kDegrees;
        const float desiredPitch = -std::atan2(dy, horizontal) * kDegrees;
        const float yawDelta = wrapDegrees(desiredYaw - current.y);
        const float pitchDelta = desiredPitch - current.x;
        const float angular = std::sqrt(yawDelta*yawDelta + pitchDelta*pitchDelta);
        if (angular > safeFov) continue;
        float score = targetSelection == 0 ? squaredDistance(origin, point) : angular; // Closest or Crosshair.
        if (targetSelection == 2 && candidate == m_previousTarget) score = -1.0f; // Keep current target if still valid.
        if (score >= bestScore) continue;
        bestScore = score;
        target = candidate;
        selectedPoint = point;
    }
    if (!target) {
        m_previousTarget = nullptr;
        return;
    }

    const Vec3 point = selectedPoint;
    m_previousTarget = target;
    m_targetToAttack = target;
    m_targetPoint = point;
    const float dx = point.x - origin.x, dy = point.y - origin.y, dz = point.z - origin.z;
    const float desiredYaw = std::atan2(-dx, dz) * kDegrees;
    const float desiredPitch = -std::atan2(dy, std::sqrt(dx*dx + dz*dz)) * kDegrees;
    m_desiredPitch = desiredPitch;
    m_desiredYaw = desiredYaw;
    m_hasTarget = true;
}

void AimAssistModule::onClientUpdate(void* playerPtr) {
    if (!enabled || !m_hasTarget || !playerPtr || playerPtr != m_trackedPlayer) return;
    const Vec2 current = static_cast<Actor*>(playerPtr)->rotation();
    if (!std::isfinite(current.x) || !std::isfinite(current.y)) return;

    if (autoAttack && gameModeAttack && m_targetToAttack) {
        const float yawError = wrapDegrees(m_desiredYaw - current.y);
        const float pitchError = m_desiredPitch - current.x;
        // Wait until aim assist has brought the camera close to the selected
        // target before swinging; the target still passes the configured FOV,
        // range, target filters, and visibility check from the selection pass.
        if (std::hypot(yawError, pitchError) <= 8.0f) {
            const auto now = std::chrono::steady_clock::now();
            if (m_nextAttack == std::chrono::steady_clock::time_point{} || now >= m_nextAttack) {
                const int low = std::clamp(std::min(minCps, maxCps), 1, 30);
                const int high = std::clamp(std::max(minCps, maxCps), 1, 30);
                const int cps = std::uniform_int_distribution<int>(low, high)(attackRng());
                m_nextAttack = now + std::chrono::milliseconds(std::max(1, 1000 / cps));
                void* gameMode = bettertools::sdk::field<void*>(
                    playerPtr, bettertools::sdk::offsets::Player::mGameMode);
                if (gameMode && reinterpret_cast<std::uintptr_t>(gameMode) >= 0x1000)
                    gameModeAttack(gameMode, m_targetToAttack, true, &m_targetPoint);
            }
        }
    }

    if (!applyTurnDelta) return;
    const float safeSmoothness = std::isfinite(smoothness)
        ? std::clamp(smoothness, 0.05f, 1.0f) : 0.25f;
    const float safeStrength = std::isfinite(aimStrength) ? std::clamp(aimStrength, 0.05f, 1.0f) : 0.35f;
    const float pitchStep = verticalAim
        ? std::clamp((m_desiredPitch - current.x) * safeSmoothness * safeStrength, -90.0f, 90.0f) : 0.0f;
    const float yawStep = horizontalAim
        ? wrapDegrees(m_desiredYaw - current.y) * safeSmoothness * safeStrength : 0.0f;
    if (std::abs(pitchStep) < 0.01f && std::abs(yawStep) < 0.01f) return;
    // Bedrock's applyTurnDelta expects an input-space pitch delta (opposite
    // sign to ActorRotationComponent pitch) and yaw delta, as in AutoBow.
    const Vec2 turnDelta{-pitchStep, yawStep};
    applyTurnDelta(playerPtr, &turnDelta);
}

void AimAssistModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    try { if (j.contains("range")) range = std::clamp(j["range"].get<float>(), 2.0f, 32.0f); } catch (...) {}
    try { if (j.contains("fov")) fov = std::clamp(j["fov"].get<float>(), 5.0f, 360.0f); } catch (...) {}
    // Read the previous setting name for existing user configs.
    try {
        if (j.contains("smoothness")) smoothness = std::clamp(j["smoothness"].get<float>(), 0.05f, 1.0f);
        else if (j.contains("strength")) smoothness = std::clamp(j["strength"].get<float>(), 0.05f, 1.0f);
    } catch (...) {}
    try { if (j.contains("targetPlayers")) targetPlayers = j["targetPlayers"].get<bool>(); } catch (...) {}
    try { if (j.contains("targetMobs")) targetMobs = j["targetMobs"].get<bool>(); } catch (...) {}
    try { if (j.contains("visibilityCheck")) visibilityCheck = j["visibilityCheck"].get<bool>(); } catch (...) {}
    try { if (j.contains("horizontalAim")) horizontalAim = j["horizontalAim"].get<bool>(); } catch (...) {}
    try { if (j.contains("verticalAim")) verticalAim = j["verticalAim"].get<bool>(); } catch (...) {}
    try { if (j.contains("weaponOnly")) weaponOnly = j["weaponOnly"].get<bool>(); } catch (...) {}
    try { if (j.contains("autoAttack")) autoAttack = j["autoAttack"].get<bool>(); } catch (...) {}
    try { if (j.contains("minCps")) minCps = std::clamp(j["minCps"].get<int>(), 1, 30); } catch (...) {}
    try { if (j.contains("maxCps")) maxCps = std::clamp(j["maxCps"].get<int>(), 1, 30); } catch (...) {}
    if (minCps > maxCps) std::swap(minCps, maxCps);
    try { if (j.contains("aimStrength")) aimStrength = std::clamp(j["aimStrength"].get<float>(), 0.05f, 1.0f); } catch (...) {}
    targetMode = parseRadio(j, "targetMode", targetMode, 2);
    aimPoint = parseRadio(j, "aimPoint", aimPoint, 3);
    targetSelection = parseRadio(j, "targetSelection", targetSelection, 2);
}
void AimAssistModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["range"] = std::isfinite(range) ? std::clamp(range, 2.0f, 32.0f) : 6.0f;
    j["fov"] = std::isfinite(fov) ? std::clamp(fov, 5.0f, 360.0f) : 30.0f;
    j["smoothness"] = std::isfinite(smoothness) ? std::clamp(smoothness, 0.05f, 1.0f) : 0.25f;
    j["targetPlayers"] = targetPlayers;
    j["targetMobs"] = targetMobs;
    j["aimStrength"] = std::isfinite(aimStrength) ? std::clamp(aimStrength, 0.05f, 1.0f) : 0.35f;
    j["visibilityCheck"] = visibilityCheck;
    j["horizontalAim"] = horizontalAim;
    j["verticalAim"] = verticalAim;
    j["weaponOnly"] = weaponOnly;
    j["autoAttack"] = autoAttack;
    j["minCps"] = std::clamp(std::min(minCps, maxCps), 1, 30);
    j["maxCps"] = std::clamp(std::max(minCps, maxCps), 1, 30);
    j["targetMode"] = radioValue(std::clamp(targetMode, 0, 2), {"Players", "Mobs", "Both"});
    j["aimPoint"] = radioValue(std::clamp(aimPoint, 0, 3), {"Head", "Chest", "Center", "Nearest Point"});
    j["targetSelection"] = radioValue(std::clamp(targetSelection, 0, 2), {"Closest", "Crosshair", "Priority"});
}
