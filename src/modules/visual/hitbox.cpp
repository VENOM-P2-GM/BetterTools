#include "hitbox.hpp"
#include "HitboxGeometry.hpp"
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
#include <chrono>
#include <cstdio>
#include <unordered_map>

typedef void (*Tessellator_begin_t)(void* tessellator, void* debugCallback, int primitiveMode, int vertexCount, int noIndices);
typedef void (*Tessellator_color_t)(void* tessellator, float r, float g, float b, float a);
typedef void (*Tessellator_vertex_t)(void* tessellator, float x, float y, float z);
typedef void (*MeshHelpers_renderMeshImmediately_t)(void* screenContext, void* tessellator, void* material, char* pad);

typedef bool (*Actor_isPlayer_t)(void* actor);
typedef bool (*Actor_isInvisible_t)(void* actor);

static HitboxModule* g_hitboxMod = nullptr;

static Tessellator_begin_t                s_tessBegin = nullptr;
static Tessellator_color_t                s_tessColor = nullptr;
static Tessellator_vertex_t               s_tessVertex = nullptr;
static MeshHelpers_renderMeshImmediately_t s_renderMesh = nullptr;

static Actor_isPlayer_t                   s_actorIsPlayer = nullptr;
static Actor_isInvisible_t                s_actorIsInvisible = nullptr;



namespace geometry = bettertools::hitbox;
using AABB = geometry::Box;
using Getter = void* (*)(void*);
static Getter s_getLocalPlayer = nullptr;
static Getter s_getHitResult = nullptr;
static bool (*s_isSolid)(void*, const bettertools::sdk::BlockPos&) = nullptr;
static constexpr int kAllActorTypes = 1;
static constexpr std::size_t kPickedActorOffset = 56; // Used for pointer comparison only.

static bool getActorAABB(void* actor, AABB& aabb) {
    if (!actor) return false;

    uintptr_t actorAddr = (uintptr_t)actor;
    uintptr_t builtInPtr = *(uintptr_t*)(actorAddr + bettertools::sdk::offsets::Actor::mStateVectorComponent);
    if (!builtInPtr) return false;

    uintptr_t aabbComponentPtr = *(uintptr_t*)(actorAddr + bettertools::sdk::offsets::Actor::mStateVectorComponent + bettertools::sdk::offsets::BuiltInActorComponents::mAABBShapeComponent);
    if (!aabbComponentPtr) return false;

    AABB value = *(AABB*)(aabbComponentPtr + bettertools::sdk::offsets::AABBShapeComponent::mAABB);
    if (!std::isfinite(value.min.x) || !std::isfinite(value.min.y) || !std::isfinite(value.min.z) ||
        !std::isfinite(value.max.x) || !std::isfinite(value.max.y) || !std::isfinite(value.max.z)) return false;
    if (value.max.x <= value.min.x || value.max.y <= value.min.y || value.max.z <= value.min.z) return false;

    aabb = value;
    return true;
}

static bettertools::sdk::Vec2 getActorRotation(void* actor) {
    bettertools::sdk::Vec2 rot = {0.f, 0.f};
    uintptr_t actorAddr = (uintptr_t)actor;
    uintptr_t rotComp = *(uintptr_t*)(actorAddr + bettertools::sdk::offsets::Actor::mActorRotationComponent);
    if (rotComp) {
        rot = *(bettertools::sdk::Vec2*)rotComp;
    }
    return rot;
}

static bool hasCategory(void* actor, uint32_t categoryBit) {
    uintptr_t actorAddr = (uintptr_t)actor;
    uint32_t categories = *(uint32_t*)(actorAddr + bettertools::sdk::offsets::Actor::mCategories);
    return (categories & categoryBit) != 0;
}



static void renderWorldOverlay(void* _this, void* screenContext) {
    if (!g_hitboxMod || !g_hitboxMod->enabled) return;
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

    using bettertools::sdk::Vec3;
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
                    s_tessColor(tessellator, ((color >> 16) & 255) / 255.0f, ((color >> 8) & 255) / 255.0f,
                                (color & 255) / 255.0f, ((color >> 24) & 255) / 255.0f);
                    previousColor = color;
                }
                if (thick) {
                    for (Vec3 point : geometry::ribbon(first, second, camera, g_hitboxMod->lineThickness * 0.005f)) emit(point);
                } else {
                    emit(first);
                    emit(second);
                }
            }
            alignas(8) char meshData[bettertools::sdk::offsets::OverlayMesh::RenderMeshDataSize]{};
            s_renderMesh(screenContext, tessellator, matInner, meshData);
        };
        if (g_hitboxMod->lineThickness > 1.0f) drawPass(true);
        drawPass(false);
        lineCount = 0;
    };

    const auto addLine = [&](Vec3 first, Vec3 second, std::uint32_t color) {
        if (lineCount == lines.size()) drawLines();
        lines[lineCount++] = {first, second, color};
    };

    const auto addRectangle = [&](Vec3 min, Vec3 max, float y, std::uint32_t color) {
        const Vec3 a{min.x, y, min.z};
        const Vec3 b{max.x, y, min.z};
        const Vec3 c{max.x, y, max.z};
        const Vec3 d{min.x, y, max.z};
        addLine(a, b, color);
        addLine(b, c, color);
        addLine(c, d, color);
        addLine(d, a, color);
    };

    using bettertools::sdk::field;
    namespace offsets = bettertools::sdk::offsets;
    auto* level = field<void*>(localPlayer, offsets::Actor::mLevel);
    auto* region = s_isSolid ? client->region() : nullptr;
    AABB localBox{};
    const bool isThirdPerson = getActorAABB(localPlayer, localBox) &&
        (camera.x < localBox.min.x - 0.4f || camera.x > localBox.max.x + 0.4f ||
         camera.z < localBox.min.z - 0.4f || camera.z > localBox.max.z + 0.4f ||
         camera.y < localBox.min.y - 0.5f || camera.y > localBox.max.y + 0.8f);

    const bettertools::sdk::NearbyActors nearby{
        static_cast<bettertools::sdk::Actor*>(localPlayer), {128.0f, 128.0f, 128.0f}, kAllActorTypes};
    void* selected = nullptr;
    if (g_hitboxMod->hitboxIndicator && level) {
        const void* hit = s_getHitResult ? s_getHitResult(level) : nullptr;
        if (!hit) hit = static_cast<bettertools::sdk::Level*>(level)->storedHitResult();
        if (hit && field<int>(hit, offsets::HitResult::mType) == 1) {
            const auto* picked = field<void*>(hit, kPickedActorOffset);
            const auto point = field<Vec3>(hit, offsets::HitResult::mPos);
            float nearest = 0.25f * 0.25f;
            for (const auto& entry : nearby.entries()) {
                auto* actor = entry.actor;
                if (!actor || actor == localPlayer ||
                    !(hasCategory(actor, 2) || (s_actorIsPlayer && s_actorIsPlayer(actor)))) continue;
                if (s_actorIsInvisible && s_actorIsInvisible(actor)) continue;
                if (picked == actor) {
                    selected = actor;
                    break;
                }
                // The native result does not always store a raw actor pointer.
                // Use its confirmed in-range impact position in that case.
                AABB box;
                if (!getActorAABB(actor, box)) continue;
                const float distance = geometry::distanceToBoxSquared(point, box);
                if (distance < nearest) {
                    nearest = distance;
                    selected = actor;
                }
            }
        }
    }

    struct History { geometry::Sample sample; double seen = 0; };
    static std::unordered_map<void*, History> history;
    static void* previousLevel = nullptr;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (previousLevel != level || !g_hitboxMod->smoothBoxes) history.clear();
    previousLevel = level;
    std::erase_if(history, [&](const auto& entry) { return now - entry.second.seen > 0.25; });

    const auto renderActor = [&](void* actor, std::uint32_t boxColor, bool isItem) {
        AABB aabb;
        if (!getActorAABB(actor, aabb)) return;
        if (g_hitboxMod->smoothBoxes) {
            auto& entry = history[actor];
            entry.seen = now;
            aabb = entry.sample.update(aabb, now);
        }
        const auto [min, max] = aabb;
        if (region && actor != localPlayer) {
            const auto center = geometry::scale(geometry::add(min, max), 0.5f);
            const auto blocked = [&](Vec3 point) {
                return geometry::occluded(camera, point, [&](const auto& pos) {
                    return s_isSolid(region, pos);
                });
            };
            const float inset = (max.y - min.y) * 0.15f;
            if (blocked(center) && blocked({center.x, max.y - inset, center.z}) &&
                blocked({center.x, min.y + inset, center.z})) return;
        }
        if (g_hitboxMod->hitboxIndicator && !isItem && actor != localPlayer) {
            boxColor = actor == selected ? g_hitboxMod->indicatorActiveColor : g_hitboxMod->indicatorDefaultColor;
        }

        addRectangle(min, max, min.y, boxColor);
        addRectangle(min, max, max.y, boxColor);
        addLine({min.x, min.y, min.z}, {min.x, max.y, min.z}, boxColor);
        addLine({max.x, min.y, min.z}, {max.x, max.y, min.z}, boxColor);
        addLine({max.x, min.y, max.z}, {max.x, max.y, max.z}, boxColor);
        addLine({min.x, min.y, max.z}, {min.x, max.y, max.z}, boxColor);

        if (isItem) return;
        const float eyeHeight = min.y + (max.y - min.y) * 0.85f;
        if (g_hitboxMod->showEyeLine) addRectangle(min, max, eyeHeight, g_hitboxMod->eyeLineColor);
        if (g_hitboxMod->showLookLine) {
            const auto rotation = getActorRotation(actor);
            constexpr float radiansPerDegree = 3.14159265f / 180.0f;
            const float yaw = rotation.y * radiansPerDegree;
            const float pitch = rotation.x * radiansPerDegree;
            const float horizontal = std::cos(pitch);
            const float length = g_hitboxMod->lookLineLength;
            const Vec3 start{(min.x + max.x) * 0.5f, eyeHeight, (min.z + max.z) * 0.5f};
            const Vec3 end{
                start.x - std::sin(yaw) * horizontal * length,
                start.y - std::sin(pitch) * length,
                start.z + std::cos(yaw) * horizontal * length,
            };
            addLine(start, end, g_hitboxMod->lookLineColor);
        }
    };

    if (g_hitboxMod->showSelf && isThirdPerson) renderActor(localPlayer, g_hitboxMod->hitboxColor, false);

    if (g_hitboxMod->showPlayers || g_hitboxMod->showEntities || g_hitboxMod->showItems) {
        for (const auto& entry : nearby.entries()) {
            auto* actor = entry.actor;
            if (!actor || actor == localPlayer) continue;
            const bool isPlayer = s_actorIsPlayer && s_actorIsPlayer(actor);
            const bool isItem = !isPlayer && !hasCategory(actor, 2);
            if (isPlayer ? !g_hitboxMod->showPlayers : isItem ? !g_hitboxMod->showItems : !g_hitboxMod->showEntities) continue;
            if (s_actorIsInvisible && s_actorIsInvisible(actor)) continue;
            renderActor(actor, isItem ? g_hitboxMod->itemColor : g_hitboxMod->hitboxColor, isItem);
        }
    }

    drawLines();

}

HitboxModule::HitboxModule()
    : Module("Hitbox", "Displays hitboxes of entities.") {

    showInMenu = true;

    g_hitboxMod = this;
}

HitboxModule::~HitboxModule() {
    if (g_hitboxMod == this) g_hitboxMod = nullptr;
}

void HitboxModule::onInit() {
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
    s_getHitResult = reinterpret_cast<Getter>(resolve(SignatureId::LevelGetHitResult));
    s_isSolid = reinterpret_cast<decltype(s_isSolid)>(resolve(SignatureId::BlockSourceIsSolidBlockingBlock));
}

void HitboxModule::onEnable() {
    bettertools::core::worldrender::subscribe(bettertools::core::worldrender::Phase::After, renderWorldOverlay);
}

void HitboxModule::onDisable() {
}

void HitboxModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    showItems = j.value("showItems", showItems);
    smoothBoxes = j.value("smoothBoxes", smoothBoxes);
    hitboxIndicator = j.value("hitboxIndicator", hitboxIndicator);
    const float thickness = j.value("lineThickness", lineThickness);
    if (std::isfinite(thickness)) lineThickness = std::clamp(thickness, 1.0f, 20.0f);
    showEntities = j.value("showEntities", showEntities);
    showPlayers = j.value("showPlayers", showPlayers);
    showSelf = j.value("showSelf", showSelf);
    showEyeLine = j.value("showEyeLine", showEyeLine);
    showLookLine = j.value("showLookLine", showLookLine);
    lookLineLength = j.value("lookLineLength", lookLineLength);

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

    parseColor("itemColor", itemColor);
    parseColor("indicatorActiveColor", indicatorActiveColor);
    parseColor("indicatorDefaultColor", indicatorDefaultColor);
    parseColor("hitboxColor", hitboxColor);
    parseColor("eyeLineColor", eyeLineColor);
    parseColor("lookLineColor", lookLineColor);
}

void HitboxModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["showItems"] = showItems;
    j["smoothBoxes"] = smoothBoxes;
    j["hitboxIndicator"] = hitboxIndicator;
    j["lineThickness"] = lineThickness;
    const auto saveColor = [&](const char* key, std::uint32_t value) {
        char hex[12];
        std::snprintf(hex, sizeof(hex), "#%08X", value);
        j[key] = hex;
    };
    saveColor("itemColor", itemColor);
    saveColor("indicatorActiveColor", indicatorActiveColor);
    saveColor("indicatorDefaultColor", indicatorDefaultColor);
    j["showEntities"] = showEntities;
    j["showPlayers"] = showPlayers;
    j["showSelf"] = showSelf;
    j["showEyeLine"] = showEyeLine;
    j["showLookLine"] = showLookLine;
    j["lookLineLength"] = lookLineLength;

    char hexH[12], hexE[12], hexL[12];
    snprintf(hexH, sizeof(hexH), "#%08X", hitboxColor);
    snprintf(hexE, sizeof(hexE), "#%08X", eyeLineColor);
    snprintf(hexL, sizeof(hexL), "#%08X", lookLineColor);

    j["hitboxColor"] = std::string(hexH);
    j["eyeLineColor"] = std::string(hexE);
    j["lookLineColor"] = std::string(hexL);
}
