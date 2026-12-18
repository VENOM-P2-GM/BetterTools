#include "aimassist.hpp"

#include "../../sdk/world/NearbyActors.hpp"
#include "../ModuleRegistry.hpp"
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

namespace {
using bettertools::sdk::Actor;
using bettertools::sdk::Vec2;
using bettertools::sdk::Vec3;
constexpr float kRadians = 0.017453292519943295f;
constexpr float kDegrees = 57.29577951308232f;
using ActorIsPlayerFn = bool (*)(void*);
ActorIsPlayerFn actorIsPlayer = nullptr;
using ApplyTurnDeltaFn = void (*)(void*, const Vec2*);
ApplyTurnDeltaFn applyTurnDelta = nullptr;

float wrapDegrees(float angle) {
    while (angle > 180.0f) angle -= 360.0f;
    while (angle < -180.0f) angle += 360.0f;
    return angle;
}
float squaredDistance(Vec3 a, Vec3 b) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return x*x + y*y + z*z;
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

void AimAssistModule::onLocalPlayerTick(void* playerPtr) {
    m_hasTarget = false;
    m_trackedPlayer = playerPtr;
    if (!enabled || !playerPtr) return;
    auto* player = static_cast<Actor*>(playerPtr);
    const float safeRange = std::isfinite(range) ? std::clamp(range, 1.0f, 12.0f) : 4.5f;
    const float safeFov = std::isfinite(fov) ? std::clamp(fov, 1.0f, 180.0f) : 35.0f;
    const float safeSmoothness = std::isfinite(smoothness) ? std::clamp(smoothness, 0.05f, 1.0f) : 0.25f;
    const Vec3 origin = player->position();
    const Vec2 current = player->rotation();
    if (!std::isfinite(origin.x) || !std::isfinite(origin.y) || !std::isfinite(origin.z) ||
        !std::isfinite(current.x) || !std::isfinite(current.y)) return;

    Actor* target = nullptr;
    float bestAngle = std::numeric_limits<float>::max();
    bettertools::sdk::NearbyActors actors(player, {safeRange, safeRange, safeRange}, 1);
    for (const auto& entry : actors.entries()) {
        Actor* candidate = entry.actor;
        if (!candidate || candidate == player) continue;
        // Player and mob are separate actor categories in Bedrock. Do not
        // require the mob bit before checking ActorIsPlayer, or player targets
        // are discarded before the player toggle can be applied.
        const bool isPlayer = actorIsPlayer && actorIsPlayer(candidate);
        const bool isMob = candidate->hasCategory(2);
        if ((!isPlayer && !isMob) || (isPlayer && !targetPlayers) || (isMob && !isPlayer && !targetMobs)) continue;
        const Vec3 position = candidate->position();
        const auto box = candidate->bounds();
        const float tx = std::clamp(origin.x, box.min.x, box.max.x);
        const float ty = (box.min.y + box.max.y) * 0.5f;
        const float tz = std::clamp(origin.z, box.min.z, box.max.z);
        const Vec3 point{tx, ty, tz};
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
        if (angular > safeFov || angular >= bestAngle) continue;
        bestAngle = angular;
        target = candidate;
    }
    if (!target) return;

    const Vec3 point{std::clamp(origin.x, target->bounds().min.x, target->bounds().max.x),
                     (target->bounds().min.y + target->bounds().max.y) * 0.5f,
                     std::clamp(origin.z, target->bounds().min.z, target->bounds().max.z)};
    const float dx = point.x - origin.x, dy = point.y - origin.y, dz = point.z - origin.z;
    const float desiredYaw = std::atan2(-dx, dz) * kDegrees;
    const float desiredPitch = -std::atan2(dy, std::sqrt(dx*dx + dz*dz)) * kDegrees;
    m_desiredPitch = desiredPitch;
    m_desiredYaw = desiredYaw;
    m_hasTarget = true;
}

void AimAssistModule::onClientUpdate(void* playerPtr) {
    if (!enabled || !m_hasTarget || !playerPtr || playerPtr != m_trackedPlayer || !applyTurnDelta) return;
    const Vec2 current = static_cast<Actor*>(playerPtr)->rotation();
    if (!std::isfinite(current.x) || !std::isfinite(current.y)) return;
    const float safeSmoothness = std::isfinite(smoothness)
        ? std::clamp(smoothness, 0.05f, 1.0f) : 0.25f;
    const float pitchStep = std::clamp((m_desiredPitch - current.x) * safeSmoothness, -90.0f, 90.0f);
    const float yawStep = wrapDegrees(m_desiredYaw - current.y) * safeSmoothness;
    if (std::abs(pitchStep) < 0.01f && std::abs(yawStep) < 0.01f) return;
    // Bedrock's applyTurnDelta expects an input-space pitch delta (opposite
    // sign to ActorRotationComponent pitch) and yaw delta, as in AutoBow.
    const Vec2 turnDelta{-pitchStep, yawStep};
    applyTurnDelta(playerPtr, &turnDelta);
}

void AimAssistModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    try { if (j.contains("range")) range = std::clamp(j["range"].get<float>(), 1.0f, 12.0f); } catch (...) {}
    try { if (j.contains("fov")) fov = std::clamp(j["fov"].get<float>(), 1.0f, 180.0f); } catch (...) {}
    // Read the previous setting name for existing user configs.
    try {
        if (j.contains("smoothness")) smoothness = std::clamp(j["smoothness"].get<float>(), 0.05f, 1.0f);
        else if (j.contains("strength")) smoothness = std::clamp(j["strength"].get<float>(), 0.05f, 1.0f);
    } catch (...) {}
    try { if (j.contains("targetPlayers")) targetPlayers = j["targetPlayers"].get<bool>(); } catch (...) {}
    try { if (j.contains("targetMobs")) targetMobs = j["targetMobs"].get<bool>(); } catch (...) {}
}
void AimAssistModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["range"] = std::isfinite(range) ? std::clamp(range, 1.0f, 12.0f) : 4.5f;
    j["fov"] = std::isfinite(fov) ? std::clamp(fov, 1.0f, 180.0f) : 35.0f;
    j["smoothness"] = std::isfinite(smoothness) ? std::clamp(smoothness, 0.05f, 1.0f) : 0.25f;
    j["targetPlayers"] = targetPlayers;
    j["targetMobs"] = targetMobs;
}
