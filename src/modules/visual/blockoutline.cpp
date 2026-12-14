#include "blockoutline.hpp"
#include "blockoutline_geometry.hpp"
#include "core/GameHooks.hpp"
#include "core/RenderState.hpp"
#include "core/WorldRenderPass.hpp"
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <bettertools/sdk/world/Level.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>

namespace {
using namespace bettertools::sdk;
using namespace bettertools::sdk::offsets;
using Begin = void (*)(void*, void*, int, int, int);
using TessColor = void (*)(void*, float, float, float, float);
using Vertex = void (*)(void*, float, float, float);
using RenderMesh = void (*)(void*, void*, void*, char*);
using Getter = void* (*)(void*);

BlockOutlineModule* module = nullptr;
Begin tessBegin = nullptr;
TessColor tessColor = nullptr;
Vertex tessVertex = nullptr;
RenderMesh renderMesh = nullptr;
Getter getLocalPlayer = nullptr;
Getter getHitResult = nullptr;
using Clock = std::chrono::steady_clock;
const auto moduleStart = Clock::now();

std::uint32_t withAlpha(std::uint32_t color, float multiplier) {
    const auto alpha = static_cast<std::uint32_t>(std::clamp(
        static_cast<float>((color >> 24) & 0xFFu) * multiplier, 0.0f, 255.0f));
    return (color & 0x00FFFFFFu) | (alpha << 24);
}

void renderBlockOutline(void* renderer, void* screenContext) {
    if (!module || !module->enabled || !tessBegin || !tessColor || !tessVertex || !renderMesh ||
        reinterpret_cast<std::uintptr_t>(renderer) < 0x1000 ||
        reinterpret_cast<std::uintptr_t>(screenContext) < 0x1000) return;

    auto* client = static_cast<bettertools::sdk::ClientInstance*>(bettertools::core::gamehooks::clientInstance());
    if (!client || client->levelRenderer() != renderer || !getLocalPlayer) return;
    auto* player = getLocalPlayer(client);
    if (reinterpret_cast<std::uintptr_t>(player) < 0x1000) return;

    auto* level = field<void*>(player, bettertools::sdk::offsets::Actor::mLevel);
    if (reinterpret_cast<std::uintptr_t>(level) < 0x1000) return;
    static void* cachedLevel = nullptr;
    static BlockPos cachedPosition{};
    static int cachedFacing = blockoutline::Up;
    static Clock::time_point lastValidBlockHit{};
    if (cachedLevel != level) {
        cachedLevel = level;
        lastValidBlockHit = {};
    }

    const auto readBlockHit = [&](const void* candidate, BlockPos& position, int& facing) {
        if (reinterpret_cast<std::uintptr_t>(candidate) < 0x1000 ||
            field<int>(candidate, bettertools::sdk::offsets::HitResult::mType) != 0) return false;
        const auto candidatePosition = field<BlockPos>(candidate, bettertools::sdk::offsets::HitResult::mBlockPos);
        const int candidateFacing = field<int>(candidate, bettertools::sdk::offsets::HitResult::mFacing);
        if (!blockoutline::validFacing(candidateFacing)) return false;
        position = candidatePosition;
        facing = candidateFacing;
        return true;
    };

    BlockPos position{};
    int facing = blockoutline::Up;
    bool hasBlockHit = readBlockHit(getHitResult ? getHitResult(level) : nullptr, position, facing);
    // The native accessor can briefly expose an in-between hit result while
    // the crosshair target is being refreshed. Try the Level-owned snapshot
    // before treating that transient state as a miss.
    if (!hasBlockHit) {
        hasBlockHit = readBlockHit(static_cast<bettertools::sdk::Level*>(level)->storedHitResult(),
                                   position, facing);
    }

    const auto now = Clock::now();
    constexpr auto kHitResultGrace = std::chrono::milliseconds(120);
    if (hasBlockHit) {
        cachedPosition = position;
        cachedFacing = facing;
        lastValidBlockHit = now;
    } else if (lastValidBlockHit != Clock::time_point{} && now - lastValidBlockHit < kHitResultGrace) {
        // Hide only after a short grace period so a single missing hit-test
        // frame does not make the block outline blink.
        position = cachedPosition;
        facing = cachedFacing;
    } else {
        return;
    }

    const auto screen = reinterpret_cast<std::uintptr_t>(screenContext);
    const auto tessellator = *reinterpret_cast<std::uintptr_t*>(screen + ScreenContext::mTessellator);
    const auto lrp = *reinterpret_cast<std::uintptr_t*>(reinterpret_cast<std::uintptr_t>(renderer) +
                                                       bettertools::sdk::offsets::LevelRenderer::mLevelRendererPlayer);
    if (tessellator < 0x1000 || lrp < 0x1000) return;
    const Vec3 camera{
        *reinterpret_cast<float*>(lrp + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos),
        *reinterpret_cast<float*>(lrp + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos + sizeof(float)),
        *reinterpret_cast<float*>(lrp + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos + sizeof(float) * 2),
    };
    if (!std::isfinite(camera.x) || !std::isfinite(camera.y) || !std::isfinite(camera.z)) return;

    void* material = bettertools::core::selectionBoxMaterial(reinterpret_cast<void*>(lrp));
    if (!material) return;
    bettertools::core::ScopedShaderColor shaderColor(screenContext);
    if (!shaderColor) return;

    const double seconds = std::chrono::duration<double>(Clock::now() - moduleStart).count();
    const float opacity = blockoutline::clampedOpacity(
        module->opacity, blockoutline::pulseMultiplier(module->pulse, seconds, module->animationSpeed));
    const std::uint32_t edgeColor = withAlpha(
        blockoutline::animatedRgb(module->color, module->rainbow, seconds, module->animationSpeed) |
            (module->color & 0xFF000000u), opacity);
    const std::uint32_t fillColor = withAlpha(
        blockoutline::animatedRgb(module->faceColor, module->rainbow, seconds, module->animationSpeed) |
            (module->faceColor & 0xFF000000u), opacity);

    const auto faceBox = blockoutline::makeBlockBox(position, module->expansion);
    // Keep the wide ribbon outside the block's depth surface (and the game's
    // native selection box) to prevent z-fighting as thickness increases.
    const float lineHalfWidth = blockoutline::lineHalfWidth(module->lineThickness);
    const float edgePadding = std::max(0.004f, lineHalfWidth + 0.003f);
    const auto edgeBox = blockoutline::makeBlockBox(position, module->expansion + edgePadding);
    const auto emit = [&](Vec3 point) {
        tessVertex(reinterpret_cast<void*>(tessellator), point.x - camera.x,
                   point.y - camera.y, point.z - camera.z);
    };
    const auto setColor = [&](std::uint32_t color) {
        tessColor(reinterpret_cast<void*>(tessellator), ((color >> 16) & 0xFFu) / 255.0f,
                  ((color >> 8) & 0xFFu) / 255.0f, (color & 0xFFu) / 255.0f,
                  ((color >> 24) & 0xFFu) / 255.0f);
    };

    if (module->showFace && !module->outlineOnly && ((fillColor >> 24) & 0xFFu) != 0) {
        alignas(8) char faceMeshData[OverlayMesh::RenderMeshDataSize]{};
        const auto face = blockoutline::boxFace(faceBox, facing);
        // Tessellator primitive 1 is a quad (not a triangle list). Emit a
        // reversed copy as well so the face stays visible from either side.
        tessBegin(reinterpret_cast<void*>(tessellator), nullptr, 1, 8, 0);
        setColor(fillColor);
        emit(face[0]); emit(face[1]); emit(face[2]); emit(face[3]);
        emit(face[3]); emit(face[2]); emit(face[1]); emit(face[0]);
        renderMesh(screenContext, reinterpret_cast<void*>(tessellator), material, faceMeshData);
    }

    if (module->showOutline) {
        alignas(8) char outlineMeshData[OverlayMesh::RenderMeshDataSize]{};
        const auto edges = blockoutline::boxEdges(edgeBox);
        const bool thick = module->lineThickness > 1.0f;
        tessBegin(reinterpret_cast<void*>(tessellator), nullptr, thick ? 1 : 4,
                  static_cast<int>(edges.size() * (thick ? 8 : 2)), 0);
        setColor(edgeColor);
        for (const auto& edge : edges) {
            if (thick) {
                const auto halfWidth = lineHalfWidth;
                // Mode 1 consumes independent quads. Emit both windings for
                // each camera-facing ribbon, matching the other world overlays.
                const Vec3 midpoint{(edge.from.x + edge.to.x) * 0.5f,
                                    (edge.from.y + edge.to.y) * 0.5f,
                                    (edge.from.z + edge.to.z) * 0.5f};
                Vec3 side{edge.to.x - edge.from.x, edge.to.y - edge.from.y,
                          edge.to.z - edge.from.z};
                const float length = std::sqrt(side.x * side.x + side.y * side.y + side.z * side.z);
                if (length <= 0.0001f) continue;
                side = {side.x / length, side.y / length, side.z / length};
                Vec3 view{camera.x - midpoint.x, camera.y - midpoint.y, camera.z - midpoint.z};
                const float viewLength = std::sqrt(view.x * view.x + view.y * view.y + view.z * view.z);
                if (viewLength > 0.0001f) view = {view.x / viewLength, view.y / viewLength, view.z / viewLength};
                Vec3 normal{side.y * view.z - side.z * view.y,
                            side.z * view.x - side.x * view.z,
                            side.x * view.y - side.y * view.x};
                const float normalLength = std::sqrt(normal.x * normal.x + normal.y * normal.y + normal.z * normal.z);
                if (normalLength <= 0.0001f) normal = {0.0f, 1.0f, 0.0f};
                else normal = {normal.x / normalLength, normal.y / normalLength, normal.z / normalLength};
                const Vec3 offset{normal.x * halfWidth, normal.y * halfWidth, normal.z * halfWidth};
                const Vec3 a{edge.from.x + offset.x, edge.from.y + offset.y, edge.from.z + offset.z};
                const Vec3 b{edge.from.x - offset.x, edge.from.y - offset.y, edge.from.z - offset.z};
                const Vec3 c{edge.to.x - offset.x, edge.to.y - offset.y, edge.to.z - offset.z};
                const Vec3 d{edge.to.x + offset.x, edge.to.y + offset.y, edge.to.z + offset.z};
                emit(a); emit(b); emit(c); emit(d);
                emit(d); emit(c); emit(b); emit(a);
            } else {
                emit(edge.from); emit(edge.to);
            }
        }
        renderMesh(screenContext, reinterpret_cast<void*>(tessellator), material, outlineMeshData);
    }
}

void parseColor(const nlohmann::json& j, const char* key, std::uint32_t& color) {
    if (!j.contains(key) || !j[key].is_string()) return;
    const auto value = j[key].get<std::string>();
    if (value.size() != 7 && value.size() != 9) return;
    if (value.front() != '#') return;
    try {
        std::size_t consumed = 0;
        const auto parsed = std::stoul(value.substr(1), &consumed, 16);
        if (consumed == value.size() - 1)
            color = static_cast<std::uint32_t>(parsed) | (consumed == 6 ? 0xFF000000u : 0u);
    } catch (...) {}
}

void saveColor(nlohmann::json& j, const char* key, std::uint32_t value) {
    char text[12];
    std::snprintf(text, sizeof(text), "#%08X", value);
    j[key] = text;
}
} // namespace

BlockOutlineModule::BlockOutlineModule() : Module("Block Outline", "Highlights the block under your crosshair.") {
    module = this;
}

BlockOutlineModule::~BlockOutlineModule() {
    if (module == this) module = nullptr;
}

void BlockOutlineModule::onInit() {
    using bettertools::memory::SignatureId;
    using bettertools::memory::resolve;
    tessBegin = reinterpret_cast<Begin>(resolve(SignatureId::TessellatorBegin));
    tessColor = reinterpret_cast<TessColor>(resolve(SignatureId::TessellatorColor));
    tessVertex = reinterpret_cast<Vertex>(resolve(SignatureId::TessellatorVertex));
    renderMesh = reinterpret_cast<RenderMesh>(resolve(SignatureId::MeshHelpersRenderMeshImmediately2));
    getLocalPlayer = reinterpret_cast<Getter>(resolve(SignatureId::ClientInstanceGetLocalPlayer));
    getHitResult = reinterpret_cast<Getter>(resolve(SignatureId::LevelGetHitResult));
}

void BlockOutlineModule::onEnable() {
    bettertools::core::worldrender::subscribe(bettertools::core::worldrender::Phase::After, renderBlockOutline);
}

void BlockOutlineModule::onDisable() {}

void BlockOutlineModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    showOutline = j.value("showOutline", showOutline);
    showFace = j.value("showFace", showFace);
    outlineOnly = j.value("outlineOnly", outlineOnly);
    rainbow = j.value("rainbow", rainbow);
    pulse = j.value("pulse", pulse);
    const auto readFloat = [&](const char* key, float& target, float minimum, float maximum) {
        const float value = j.value(key, target);
        if (std::isfinite(value)) target = std::clamp(value, minimum, maximum);
    };
    readFloat("lineThickness", lineThickness, 0.5f, 12.0f);
    readFloat("expansion", expansion, 0.0f, 0.05f);
    readFloat("opacity", opacity, 0.0f, 1.0f);
    readFloat("animationSpeed", animationSpeed, 0.05f, 1.0f);
    parseColor(j, "color", color);
    parseColor(j, "faceColor", faceColor);
}

void BlockOutlineModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["showOutline"] = showOutline;
    j["showFace"] = showFace;
    j["outlineOnly"] = outlineOnly;
    j["rainbow"] = rainbow;
    j["pulse"] = pulse;
    j["lineThickness"] = lineThickness;
    j["expansion"] = expansion;
    j["opacity"] = opacity;
    j["animationSpeed"] = animationSpeed;
    saveColor(j, "color", color);
    saveColor(j, "faceColor", faceColor);
}
