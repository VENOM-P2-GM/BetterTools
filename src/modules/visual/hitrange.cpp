#include "hitrange.hpp"
#include "HitboxGeometry.hpp"
#include "HitRangeGeometry.hpp"
#include "core/GameHooks.hpp"
#include <bettertools/memory/Signatures.hpp>
#include "core/WorldRenderPass.hpp"
#include "core/RenderState.hpp"
#include "sdk/world/NearbyActors.hpp"
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>

#include <bettertools/sdk/Offsets.hpp>
#include <cmath>
#include <string>
#include <array>
#include <cstdio>

typedef void (*Tessellator_begin_t)(void* tessellator, void* debugCallback, int primitiveMode, int vertexCount, int noIndices);
typedef void (*Tessellator_color_t)(void* tessellator, float r, float g, float b, float a);
typedef void (*Tessellator_vertex_t)(void* tessellator, float x, float y, float z);
typedef void (*MeshHelpers_renderMeshImmediately_t)(void* screenContext, void* tessellator, void* material, char* pad);

typedef bool (*Actor_isPlayer_t)(void* actor);
typedef bool (*Actor_isInvisible_t)(void* actor);

static HitRangeModule* g_hitrangeMod = nullptr;

static Tessellator_begin_t                s_tessBegin = nullptr;
static Tessellator_color_t                s_tessColor = nullptr;
static Tessellator_vertex_t               s_tessVertex = nullptr;
static MeshHelpers_renderMeshImmediately_t s_renderMesh = nullptr;

static Actor_isPlayer_t                   s_actorIsPlayer = nullptr;
static Actor_isInvisible_t                s_actorIsInvisible = nullptr;

using bettertools::hitbox::Vec3;
using Getter = void* (*)(void*);
static Getter s_getLocalPlayer = nullptr;
static bool (*s_isSolid)(void*, const bettertools::sdk::BlockPos&) = nullptr;
static constexpr int kAllActorTypes = 1;
static constexpr std::size_t kMaxCircles = 16;

static bool getActorAABB(void* actor, bettertools::sdk::AABB& aabb) {
    if (!actor) return false;

    uintptr_t actorAddr = (uintptr_t)actor;
    uintptr_t builtInPtr = *(uintptr_t*)(actorAddr + bettertools::sdk::offsets::Actor::mStateVectorComponent);
    if (!builtInPtr) return false;

    uintptr_t aabbComponentPtr = *(uintptr_t*)(actorAddr + bettertools::sdk::offsets::Actor::mStateVectorComponent + bettertools::sdk::offsets::BuiltInActorComponents::mAABBShapeComponent);
    if (!aabbComponentPtr) return false;

    aabb = *(bettertools::sdk::AABB*)(aabbComponentPtr + bettertools::sdk::offsets::AABBShapeComponent::mAABB);
    if (!std::isfinite(aabb.min.x) || !std::isfinite(aabb.min.y) || !std::isfinite(aabb.min.z) ||
        !std::isfinite(aabb.max.x) || !std::isfinite(aabb.max.y) || !std::isfinite(aabb.max.z)) return false;
    if (aabb.max.x <= aabb.min.x || aabb.max.y <= aabb.min.y || aabb.max.z <= aabb.min.z) return false;
    return true;
}

static bool hasCategory(void* actor, uint32_t categoryBit) {
    uintptr_t actorAddr = (uintptr_t)actor;
    uint32_t categories = *(uint32_t*)(actorAddr + bettertools::sdk::offsets::Actor::mCategories);
    return (categories & categoryBit) != 0;
}

static void renderWorldOverlay(void* _this, void* screenContext) {
    if (!g_hitrangeMod || !g_hitrangeMod->enabled) return;
    auto* client = static_cast<bettertools::sdk::ClientInstance*>(bettertools::core::gamehooks::clientInstance());
    if (!_this || !client || client->levelRenderer() != _this || !s_getLocalPlayer) return;
    auto* localPlayer = s_getLocalPlayer(client);
    if (!localPlayer) return;
    if (!s_tessBegin || !s_tessColor || !s_tessVertex || !s_renderMesh) return;
    if (!screenContext || (uintptr_t)screenContext < 0x1000) return;

    uintptr_t tessellatorPtr = *(uintptr_t*)((uintptr_t)screenContext + bettertools::sdk::offsets::ScreenContext::mTessellator);
    if (!tessellatorPtr || tessellatorPtr < 0x1000) return;
    void* tessellator = (void*)tessellatorPtr;

    uintptr_t lrpPtr = *(uintptr_t*)((uintptr_t)_this + bettertools::sdk::offsets::LevelRenderer::mLevelRendererPlayer);
    if (!lrpPtr || lrpPtr < 0x1000) return;

    float camX = *(float*)(lrpPtr + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos);
    float camY = *(float*)(lrpPtr + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos + 4);
    float camZ = *(float*)(lrpPtr + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos + 8);

    auto* matInner = bettertools::core::selectionBoxMaterial(reinterpret_cast<void*>(lrpPtr));
    if (!matInner) return;

    bettertools::core::ScopedShaderColor shaderColor(screenContext);
    if (!shaderColor) return;

    struct Line {
        Vec3 first;
        Vec3 second;
        std::uint32_t color;
    };

    std::array<Line, 512> lines;
    std::size_t lineCount = 0;

    const Vec3 camera{camX, camY, camZ};
    const auto drawLines = [&] {
        if (!lineCount) return;
        const auto drawPass = [&](bool thick) {
            s_tessBegin(tessellator, nullptr, thick ? 1 : 4,
                        static_cast<int>(lineCount * (thick ? 8 : 2)), 0);
            std::uint32_t previousColor = 0;
            const auto emit = [&](Vec3 point) {
                s_tessVertex(tessellator, point.x - camX, point.y - camY, point.z - camZ);
            };
            for (std::size_t index = 0; index < lineCount; ++index) {
                const auto& [first, second, color] = lines[index];
                if (index == 0 || color != previousColor) {
                    const float alpha = ((color >> 24) & 255) / 255.0f * g_hitrangeMod->circleOpacity;
                    s_tessColor(tessellator, ((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f,
                                (color & 255) / 255.0f, alpha);
                    previousColor = color;
                }
                if (thick) {
                    for (Vec3 point : bettertools::hitbox::ribbon(first, second, camera, g_hitrangeMod->lineThickness * 0.005f)) emit(point);
                } else {
                    emit(first);
                    emit(second);
                }
            }
            alignas(8) char meshData[bettertools::sdk::offsets::OverlayMesh::RenderMeshDataSize]{};
            s_renderMesh(screenContext, tessellator, matInner, meshData);
        };
        if (g_hitrangeMod->lineThickness > 1.0f) drawPass(true);
        drawPass(false);
        lineCount = 0;
    };

    const auto addLine = [&](Vec3 first, Vec3 second, std::uint32_t color) {
        if (lineCount == lines.size()) drawLines();
        lines[lineCount++] = {first, second, color};
    };

    const auto addCircle = [&](Vec3 center, float radius, std::uint32_t color) {
        const int segments = bettertools::hitrange::circleSegments(radius);
        const float step = 6.2831853f / static_cast<float>(segments);
        for (int i = 0; i < segments; ++i) {
            const float a = step * static_cast<float>(i);
            const float b = step * static_cast<float>(i + 1);
            addLine(bettertools::hitrange::circlePoint(center, radius, a),
                    bettertools::hitrange::circlePoint(center, radius, b), color);
        }
    };

    bettertools::sdk::AABB localBox{};
    if (!getActorAABB(localPlayer, localBox)) return;
    // The game measures reach from the player's position to the target's
    // hitbox surface, so use the player's center rather than the AABB corner.
    const Vec3 localCenter{(localBox.min.x + localBox.max.x) * 0.5f,
                           localBox.min.y,
                           (localBox.min.z + localBox.max.z) * 0.5f};

    const float search = std::max(64.0f, g_hitrangeMod->hitRange + 8.0f);
    const bettertools::sdk::NearbyActors nearby{
        static_cast<bettertools::sdk::Actor*>(localPlayer), {search, search, search}, kAllActorTypes};
    auto* region = s_isSolid ? client->region() : nullptr;
    const bool occludedEnabled = g_hitrangeMod->occlusion && region;
    const auto isOccluded = [&](Vec3 point) {
        return bettertools::hitbox::occluded(camera, point, [&](const auto& pos) {
            return s_isSolid(region, pos);
        });
    };

    if (g_hitrangeMod->showSelfRange && (!occludedEnabled || !isOccluded(localCenter))) {
        addCircle(localCenter, g_hitrangeMod->hitRange, g_hitrangeMod->colorSelfRange);
    }

    std::size_t drawn = 0;
    for (const auto& entry : nearby.entries()) {
        if (drawn >= kMaxCircles) break;
        auto* actor = entry.actor;
        if (!actor || actor == localPlayer) continue;
        const bool isPlayer = s_actorIsPlayer && s_actorIsPlayer(actor);
        const bool isLiving = hasCategory(actor, 2);
        if (isPlayer ? !g_hitrangeMod->showPlayers : !(g_hitrangeMod->showEntities && isLiving)) continue;
        if (s_actorIsInvisible && s_actorIsInvisible(actor)) continue;
        bettertools::sdk::AABB box{};
        if (!getActorAABB(actor, box)) continue;
        const Vec3 feet{box.min.x, box.min.y, box.min.z};
        if (occludedEnabled && isOccluded(feet)) continue;
        const bool inRange = bettertools::hitrange::isWithinBoxRange(
            localCenter, box, g_hitrangeMod->hitRange);
        addCircle(feet, g_hitrangeMod->hitRange,
                  inRange ? g_hitrangeMod->colorInRange : g_hitrangeMod->colorOutOfRange);
        ++drawn;
    }

    drawLines();
}

HitRangeModule::HitRangeModule()
    : Module("HitRange", "Displays hit-range circles around players.") {

    showInMenu = true;

    g_hitrangeMod = this;
}

HitRangeModule::~HitRangeModule() {
    if (g_hitrangeMod == this) g_hitrangeMod = nullptr;
}

void HitRangeModule::onInit() {
    uintptr_t tb = bettertools::memory::resolve(bettertools::memory::SignatureId::TessellatorBegin);
    if (tb) s_tessBegin = (Tessellator_begin_t)tb;

    uintptr_t tc = bettertools::memory::resolve(bettertools::memory::SignatureId::TessellatorColor);
    if (tc) s_tessColor = (Tessellator_color_t)tc;

    uintptr_t tv = bettertools::memory::resolve(bettertools::memory::SignatureId::TessellatorVertex);
    if (tv) s_tessVertex = (Tessellator_vertex_t)tv;

    uintptr_t rm = bettertools::memory::resolve(bettertools::memory::SignatureId::MeshHelpersRenderMeshImmediately2);
    if (rm) {
        s_renderMesh = (MeshHelpers_renderMeshImmediately_t)rm;
    }

    uintptr_t aip = bettertools::memory::resolve(bettertools::memory::SignatureId::ActorIsPlayer);
    if (aip) s_actorIsPlayer = (Actor_isPlayer_t)aip;

    uintptr_t aii = bettertools::memory::resolve(bettertools::memory::SignatureId::ActorIsInvisible);
    if (aii) s_actorIsInvisible = (Actor_isInvisible_t)aii;

    bettertools::sdk::NearbyActors::initialize();

    using bettertools::memory::SignatureId;
    using bettertools::memory::resolve;
    s_getLocalPlayer = reinterpret_cast<Getter>(resolve(SignatureId::ClientInstanceGetLocalPlayer));
    s_isSolid = reinterpret_cast<decltype(s_isSolid)>(resolve(SignatureId::BlockSourceIsSolidBlockingBlock));
}

void HitRangeModule::onEnable() {
    bettertools::core::worldrender::subscribe(bettertools::core::worldrender::Phase::After, renderWorldOverlay);
}

void HitRangeModule::onDisable() {
}

void HitRangeModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    const float range = j.value("hitRange", hitRange);
    if (std::isfinite(range)) hitRange = std::clamp(range, 0.5f, 200.0f);
    showPlayers = j.value("showPlayers", showPlayers);
    showSelfRange = j.value("showSelfRange", showSelfRange);
    showEntities = j.value("showEntities", showEntities);
    occlusion = j.value("occlusion", occlusion);
    const float thickness = j.value("lineThickness", lineThickness);
    if (std::isfinite(thickness)) lineThickness = std::clamp(thickness, 0.0f, 20.0f);
    const float opacity = j.value("circleOpacity", circleOpacity);
    if (std::isfinite(opacity)) circleOpacity = std::clamp(opacity, 0.0f, 1.0f);

    auto parseColor = [&](const std::string& key, uint32_t& outColor) {
        if (j.contains(key)) {
            std::string hexStr = j[key].get<std::string>();
            if (!hexStr.empty() && hexStr[0] == '#') {
                try {
                    std::size_t consumed = 0;
                    const auto parsed = std::stoul(hexStr.substr(1), &consumed, 16);
                    if (consumed == hexStr.size() - 1 && (consumed == 6 || consumed == 8)) {
                        outColor = static_cast<std::uint32_t>(parsed) | (consumed == 6 ? 0xFF000000u : 0u);
                    }
                } catch (...) {}
            }
        }
    };

    parseColor("colorInRange", colorInRange);
    parseColor("colorOutOfRange", colorOutOfRange);
    parseColor("colorSelfRange", colorSelfRange);
}

void HitRangeModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["hitRange"] = hitRange;
    j["showPlayers"] = showPlayers;
    j["showSelfRange"] = showSelfRange;
    j["showEntities"] = showEntities;
    j["occlusion"] = occlusion;
    j["lineThickness"] = lineThickness;
    j["circleOpacity"] = circleOpacity;

    const auto saveColor = [&](const char* key, std::uint32_t value) {
        char hex[12];
        std::snprintf(hex, sizeof(hex), "#%08X", value);
        j[key] = hex;
    };
    saveColor("colorInRange", colorInRange);
    saveColor("colorOutOfRange", colorOutOfRange);
    saveColor("colorSelfRange", colorSelfRange);
}
