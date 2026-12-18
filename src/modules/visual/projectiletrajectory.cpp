#include "projectiletrajectory.hpp"
#include "blockoutline_geometry.hpp"
#include "HitboxGeometry.hpp"

#include "core/GameHooks.hpp"
#include "core/RenderState.hpp"
#include "core/WorldRenderPass.hpp"
#include "sdk/world/NearbyActors.hpp"

#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/Types.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <bettertools/events/EventBus.hpp>
#include <bettertools/events/GameModeActionEvent.hpp>
#include <bettertools/events/ContainerSlotSelectedEvent.hpp>
#include <bettertools/events/FrameEvent.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace bettertools::sdk;

using TessBegin = void (*)(void*, void*, int, int, int);
using TessColor = void (*)(void*, float, float, float, float);
using TessVertex = void (*)(void*, float, float, float);
using RenderMesh = void (*)(void*, void*, void*, char*);
using Getter = void* (*)(void*);

static ProjectileTrajectoryModule* g_ptp = nullptr;
static TessBegin s_tessBegin = nullptr;
static TessColor s_tessColor = nullptr;
static TessVertex s_tessVertex = nullptr;
static RenderMesh s_renderMesh = nullptr;
static Getter s_getLocalPlayer = nullptr;
static bool (*s_isSolid)(void*, const BlockPos&) = nullptr;
using GetCarriedItemFn = void* (*)(void*);
using GetRawNameFn = std::string (*)(void*);
static GetCarriedItemFn s_getCarriedItem = nullptr;
static GetRawNameFn s_getRawNameId = nullptr;
using Clock = std::chrono::steady_clock;
static bool (*s_isPlayer)(void*) = nullptr;
static bool (*s_isInvisible)(void*) = nullptr;
static bool s_isDrawingBow = false;
static Clock::time_point s_lastUseItem = Clock::now() - std::chrono::seconds(5);
static Clock::time_point s_drawStart = Clock::now();
static const auto kStartTime = Clock::now();

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static std::uint32_t parseHexColor(const std::string& text, std::uint32_t fallback) {
    if (text.empty() || text[0] != '#') return fallback;
    std::string hex = text.substr(1);
    if (hex.size() != 6 && hex.size() != 8) return fallback;
    try {
        std::size_t consumed = 0;
        auto v = std::stoul(hex, &consumed, 16);
        if (consumed != hex.size()) return fallback;
        if (hex.size() == 6) return 0xFF000000u | static_cast<std::uint32_t>(v);
        return static_cast<std::uint32_t>(v);
    } catch (...) { return fallback; }
}
static std::string toHexColor(std::uint32_t c) {
    char buf[12];
    std::snprintf(buf, sizeof(buf), "#%08X", c);
    return std::string(buf);
}
static std::uint32_t withAlpha(std::uint32_t color, float mult) {
    float a = ((color >> 24) & 0xFF) / 255.0f * mult;
    a = std::clamp(a, 0.0f, 1.0f);
    return (color & 0x00FFFFFFu) | (static_cast<std::uint32_t>(a * 255.0f) << 24);
}
static std::string toLowerCopy(std::string s) {
    for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}
static bool containsIgnoreCase(const std::string& hay, const std::string& needle) {
    if (needle.empty()) return false;
    std::string h = toLowerCopy(hay);
    std::string n = toLowerCopy(needle);
    return h.find(n) != std::string::npos;
}

// Physics definition
struct Physics {
    float gravity = 0.03f;
    float drag = 0.99f;
    float power = 1.5f;
    float pitchOffset = 0.0f; // degrees, negative = upward
    bool posDragAccel = false; // false = Accel,Drag,Pos (throwable) true= Pos,Drag,Accel (arrow/trident)
};

// Ray vs AABB for segment (start->end)
static bool segmentVsAABB(Vec3 start, Vec3 end, AABB box, float& outT, Vec3& outHit) {
    Vec3 dir{end.x - start.x, end.y - start.y, end.z - start.z};
    float tMin = 0.0f;
    float tMax = 1.0f;
    // slab
    for (int i = 0; i < 3; ++i) {
        float s = (i == 0 ? start.x : (i == 1 ? start.y : start.z));
        float d = (i == 0 ? dir.x : (i == 1 ? dir.y : dir.z));
        float bmin = (i == 0 ? box.min.x : (i == 1 ? box.min.y : box.min.z));
        float bmax = (i == 0 ? box.max.x : (i == 1 ? box.max.y : box.max.z));
        if (std::abs(d) < 1e-8f) {
            if (s < bmin || s > bmax) return false;
        } else {
            float ood = 1.0f / d;
            float t1 = (bmin - s) * ood;
            float t2 = (bmax - s) * ood;
            if (t1 > t2) std::swap(t1, t2);
            tMin = std::max(tMin, t1);
            tMax = std::min(tMax, t2);
            if (tMin > tMax) return false;
        }
    }
    outT = tMin;
    outHit = {start.x + dir.x * tMin, start.y + dir.y * tMin, start.z + dir.z * tMin};
    return true;
}

static bool getActorAABBSimple(void* actor, AABB& out) {
    if (!actor || reinterpret_cast<std::uintptr_t>(actor) < 0x1000) return false;
    std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(actor);
    std::uintptr_t state = *reinterpret_cast<std::uintptr_t*>(addr + bettertools::sdk::offsets::Actor::mStateVectorComponent);
    if (!state || state < 0x1000) return false;
    std::uintptr_t aabbPtr = *reinterpret_cast<std::uintptr_t*>(addr + bettertools::sdk::offsets::Actor::mStateVectorComponent + bettertools::sdk::offsets::BuiltInActorComponents::mAABBShapeComponent);
    if (!aabbPtr || aabbPtr < 0x1000) return false;
    out = *reinterpret_cast<AABB*>(aabbPtr + bettertools::sdk::offsets::AABBShapeComponent::mAABB);
    if (!std::isfinite(out.min.x) || !std::isfinite(out.min.y) || !std::isfinite(out.min.z)) return false;
    if (!std::isfinite(out.max.x) || !std::isfinite(out.max.y) || !std::isfinite(out.max.z)) return false;
    if (out.max.x <= out.min.x || out.max.y <= out.min.y || out.max.z <= out.min.z) return false;
    return true;
}

static AABB inflateAABB(AABB b, float v) {
    b.min.x -= v; b.min.y -= v; b.min.z -= v;
    b.max.x += v; b.max.y += v; b.max.z += v;
    return b;
}

// Sample sub-steps for block collision between two points
static bool firstSolidBetween(Vec3 from, Vec3 to, void* region, BlockPos& outBlock, Vec3& outPos) {
    if (!region || !s_isSolid) return false;
    // sample more points for high velocity (arrows up to 3 blocks/tick) to avoid tunneling
    float dist = std::sqrt((to.x-from.x)*(to.x-from.x)+(to.y-from.y)*(to.y-from.y)+(to.z-from.z)*(to.z-from.z));
    int steps = dist > 1.5f ? 24 : 12;
    for (int i = 0; i <= steps; ++i) {
        float t = static_cast<float>(i) / steps;
        Vec3 p{from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t, from.z + (to.z - from.z) * t};
        BlockPos bp{static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.y)), static_cast<int>(std::floor(p.z))};
        if (s_isSolid(region, bp)) {
            outBlock = bp;
            outPos = p;
            return true;
        }
    }
    return false;
}

// Which projectile are we holding?
enum class ProjKind { None, Bow, Crossbow, Trident, Snowball, Egg, EnderPearl, Potion, ExpBottle, FishingRod, WindCharge, Firework, IceBall };

static ProjKind classifyItem(const std::string& rawId) {
    if (rawId.empty()) return ProjKind::None;
    // rawId often like "snowball", "ender_pearl", "bow" without minecraft: prefix
    if (containsIgnoreCase(rawId, "crossbow")) return ProjKind::Crossbow;
    if (containsIgnoreCase(rawId, "bow") && !containsIgnoreCase(rawId, "crossbow")) return ProjKind::Bow;
    if (containsIgnoreCase(rawId, "trident")) return ProjKind::Trident;
    if (containsIgnoreCase(rawId, "snowball")) return ProjKind::Snowball;
    // Fix: only exact "egg" projectile, not spawn eggs (zombie_spawn_egg etc.)
    {
        std::string low = toLowerCopy(rawId);
        if (low == "egg" || low == "minecraft:egg") return ProjKind::Egg;
        // reject spawn eggs
        if (containsIgnoreCase(low, "spawn_egg")) return ProjKind::None;
        if (low == "egg") return ProjKind::Egg;
    }
    if (containsIgnoreCase(rawId, "ender_pearl") || containsIgnoreCase(rawId, "enderpearl")) return ProjKind::EnderPearl;
    if (containsIgnoreCase(rawId, "experience_bottle") || containsIgnoreCase(rawId, "xp_bottle") || containsIgnoreCase(rawId, "exp_bottle")) return ProjKind::ExpBottle;
    if (containsIgnoreCase(rawId, "potion")) return ProjKind::Potion;
    if (containsIgnoreCase(rawId, "fishing_rod")) return ProjKind::FishingRod;
    if (containsIgnoreCase(rawId, "wind_charge") || containsIgnoreCase(rawId, "windcharge") || (containsIgnoreCase(rawId, "wind") && containsIgnoreCase(rawId, "charge"))) return ProjKind::WindCharge;
    if (containsIgnoreCase(rawId, "firework") || containsIgnoreCase(rawId, "rocket") || containsIgnoreCase(rawId, "fire_charge")) return ProjKind::Firework;
    if (containsIgnoreCase(rawId, "ice_bomb") || containsIgnoreCase(rawId, "ice_ball")) return ProjKind::IceBall;
    return ProjKind::None;
}

static bool shouldShowForKind(ProjKind k) {
    if (!g_ptp) return false;
    switch (k) {
        case ProjKind::Bow: return g_ptp->m_enabledBow;
        case ProjKind::Crossbow: return g_ptp->m_enabledCrossbow;
        case ProjKind::Trident: return g_ptp->m_enabledTrident;
        case ProjKind::Snowball: return g_ptp->m_enabledSnowball;
        case ProjKind::Egg: return g_ptp->m_enabledEgg;
        case ProjKind::EnderPearl: return g_ptp->m_enabledEnderPearl;
        case ProjKind::Potion: return g_ptp->m_enabledPotion;
        case ProjKind::ExpBottle: return g_ptp->m_enabledExpBottle;
        case ProjKind::FishingRod: return g_ptp->m_enabledFishingRod;
        case ProjKind::WindCharge: return g_ptp->m_enabledWindCharge;
        case ProjKind::Firework: return g_ptp->m_enabledFirework;
        case ProjKind::IceBall: return g_ptp->m_enabledIceBall;
        default: return false;
    }
}

static float getBowDrawPower(float maxPower) {
    if (!s_isDrawingBow) return maxPower;
    // elapsed since draw start
    double elapsedSec = std::chrono::duration<double>(Clock::now() - s_drawStart).count();
    // Bedrock bow charge ~1.0s = 20 ticks to full. Clamp 0..1.0
    float ticks = static_cast<float>(elapsedSec * 20.0);
    ticks = std::clamp(ticks, 0.0f, 20.0f);
    float f = ticks / 20.0f;
    float powerScale = (f * f + f * 2.0f) / 3.0f;
    powerScale = std::clamp(powerScale, 0.0f, 1.0f);
    // If just started (<0.15s) give min power to avoid 0-length line, else scale
    float p = powerScale * maxPower;
    // Ensure at least 0.2*max for visual feedback immediately
    if (p < 0.15f * maxPower) p = 0.15f * maxPower;
    return p;
}

static Physics physicsForKind(ProjKind k) {
    Physics p{};
    float gravMult = g_ptp ? g_ptp->m_gravityMultiplier : 1.0f;
    switch (k) {
        case ProjKind::Bow:
            p.gravity = 0.05f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? getBowDrawPower(g_ptp->m_bowPower) : 3.0f;
            p.posDragAccel = true;
            p.pitchOffset = 0.0f;
            break;
        case ProjKind::Crossbow:
            p.gravity = 0.05f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_crossbowPower : 3.15f;
            p.posDragAccel = true;
            p.pitchOffset = 0.0f;
            break;
        case ProjKind::Trident:
            p.gravity = 0.05f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_tridentPower : 3.0f;
            p.posDragAccel = true;
            p.pitchOffset = 0.0f;
            break;
        case ProjKind::Snowball:
        case ProjKind::Egg:
            p.gravity = 0.03f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_throwPower : 1.5f;
            p.posDragAccel = false;
            p.pitchOffset = 0.0f;
            break;
        case ProjKind::EnderPearl:
            p.gravity = 0.03f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_enderPearlPower : 1.65f;
            p.posDragAccel = false;
            p.pitchOffset = 0.0f;
            break;
        case ProjKind::Potion:
            p.gravity = 0.05f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_potionPower : 0.5f;
            p.pitchOffset = -20.0f; // as per Java: potion pitch -20 deg
            p.posDragAccel = false;
            break;
        case ProjKind::ExpBottle:
            p.gravity = 0.07f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_expBottlePower : 0.7f;
            p.pitchOffset = -20.0f;
            p.posDragAccel = false;
            break;
        case ProjKind::FishingRod:
            p.gravity = 0.03f * gravMult; // Bedrock bobber - tuned for accuracy
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_fishingRodPower : 1.1f;
            p.pitchOffset = -2.0f;
            p.posDragAccel = false;
            break;
        case ProjKind::WindCharge:
            p.gravity = 0.03f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_windChargePower : 1.9f;
            p.posDragAccel = false;
            p.pitchOffset = 0.0f;
            break;
        case ProjKind::Firework:
            p.gravity = 0.015f * gravMult; // firework rises
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_fireworkPower : 1.8f;
            p.pitchOffset = -4.0f;
            p.posDragAccel = false;
            break;
        case ProjKind::IceBall:
            p.gravity = 0.03f * gravMult;
            p.drag = 0.99f;
            p.power = g_ptp ? g_ptp->m_iceBallPower : 1.5f;
            p.pitchOffset = 0.0f;
            p.posDragAccel = false;
            break;
        default: break;
    }
    return p;
}

static std::string getHeldRawId(void* player) {
    if (!player || !s_getCarriedItem || !s_getRawNameId) return {};
    void* stack = s_getCarriedItem(player);
    if (!stack || reinterpret_cast<std::uintptr_t>(stack) < 0x1000) return {};
    // Check valid byte
    // Inventory::ItemStackValid offset 0x23
    try {
        auto* bytes = reinterpret_cast<std::byte*>(stack);
        std::uint8_t valid = static_cast<std::uint8_t>(bytes[bettertools::sdk::offsets::Inventory::ItemStackValid]);
        if (valid == 0) return {};
        // Keep line during throw animation even if count briefly 0 - don't hide immediately
    } catch (...) { return {}; }
    std::string name = s_getRawNameId(stack);
    return name;
}

// ---------------------------------------------------------------------------
// Simulation
// ---------------------------------------------------------------------------

struct TrajectoryResult {
    std::vector<Vec3> points;
    bool hitBlock = false;
    BlockPos hitBlockPos{};
    Vec3 hitPos{};
    bool hitEntity = false;
    AABB hitEntityBox{};
    ProjKind kind = ProjKind::None;
};

static TrajectoryResult simulate(const Vec3& eye, const Vec2& rot, ProjKind kind, void* region, void* localPlayer) {
    TrajectoryResult result;
    result.kind = kind;
    if (kind == ProjKind::None) return result;

    Physics phys = physicsForKind(kind);
    // pitch with offset
    float yaw = rot.y;
    float pitch = rot.x + phys.pitchOffset;
    pitch = std::clamp(pitch, -90.0f, 90.0f);

    const float yawRad = yaw * 0.01745329252f;
    const float pitchRad = pitch * 0.01745329252f;
    float cosPitch = std::cos(pitchRad);
    Vec3 dir{
        -std::sin(yawRad) * cosPitch,
        -std::sin(pitchRad),
         std::cos(yawRad) * cosPitch
    };
    // normalize (should already be)
    float len = std::sqrt(dir.x*dir.x + dir.y*dir.y + dir.z*dir.z);
    if (len > 1e-6f) { dir.x/=len; dir.y/=len; dir.z/=len; }

    Vec3 vel{dir.x * phys.power, dir.y * phys.power, dir.z * phys.power};

    // If player is moving, add a bit of velocity? Skip for now or add 0.1 * player motion
    // We could try to get player velocity from stateVector component offset 0x? Pos is at 0, vel maybe at +0xC? Unknown. So skip.

    // Start position: either eye (crosshair) or hand/item position
    // For accuracy, throwables use eye (crosshair) directly - they spawn from eye in Bedrock
    Vec3 pos = eye;
    bool isMuzzle = (kind == ProjKind::Bow || kind == ProjKind::Crossbow || kind == ProjKind::Trident);
    bool isThrowable = (kind == ProjKind::Snowball || kind == ProjKind::Egg || kind == ProjKind::EnderPearl ||
                       kind == ProjKind::Potion || kind == ProjKind::ExpBottle || kind == ProjKind::WindCharge ||
                       kind == ProjKind::IceBall);
    bool isSpecial = (kind == ProjKind::FishingRod || kind == ProjKind::Firework);
    bool useHand;
    if (isMuzzle) {
        useHand = g_ptp && g_ptp->m_muzzleFromHand;
    } else if (isThrowable) {
        useHand = g_ptp && g_ptp->m_trajectoryFromHand && !g_ptp->m_throwableFromEye;
    } else if (isSpecial) {
        // FishingRod/Firework: use eye for accuracy, toggle via throwable eye switch
        useHand = g_ptp && g_ptp->m_trajectoryFromHand && !g_ptp->m_throwableFromEye;
        // if m_muzzleFromHand false -> also force eye for specials
        if (g_ptp && !g_ptp->m_muzzleFromHand) useHand = false;
    } else {
        useHand = g_ptp && g_ptp->m_trajectoryFromHand;
    }
    if (useHand) {
        // Estimate hand position from eye + forward/right/down offsets
        Vec3 worldUp{0,1,0};
        // Right = cross(dir, worldUp) - stays to the player's right side
        Vec3 cross{dir.y * worldUp.z - dir.z * worldUp.y,
                   dir.z * worldUp.x - dir.x * worldUp.z,
                   dir.x * worldUp.y - dir.y * worldUp.x};
        float crossLen = std::sqrt(cross.x*cross.x + cross.y*cross.y + cross.z*cross.z);
        Vec3 right{0,0,0};
        if (crossLen > 1e-6f) {
            right = {cross.x / crossLen, cross.y / crossLen, cross.z / crossLen};
        } else {
            right = {1,0,0}; // looking straight up/down
        }
        // Per-item muzzle offsets: bow/crossbow/trident need more forward/right to come from string/barrel
        float fwd = g_ptp->m_handForward;
        float rgh = g_ptp->m_handRight;
        float dwn = g_ptp->m_handDown;
        // Override with per-kind tuning if user hasn't customized far from defaults
        bool isDefault = (std::abs(fwd - 0.30f) < 0.01f && std::abs(rgh - 0.18f) < 0.01f && std::abs(dwn - 0.20f) < 0.01f);
        if (isDefault) {
            switch (kind) {
                case ProjKind::Bow: fwd = 0.55f; rgh = 0.32f; dwn = 0.28f; break;
                case ProjKind::Crossbow: fwd = 0.60f; rgh = 0.30f; dwn = 0.25f; break;
                case ProjKind::Trident: fwd = 0.58f; rgh = 0.28f; dwn = 0.22f; break;
                case ProjKind::Snowball:
                case ProjKind::Egg: fwd = 0.42f; rgh = 0.16f; dwn = 0.14f; break;
                case ProjKind::EnderPearl: fwd = 0.45f; rgh = 0.16f; dwn = 0.12f; break;
                case ProjKind::Potion:
                case ProjKind::ExpBottle: fwd = 0.40f; rgh = 0.14f; dwn = 0.10f; break;
                case ProjKind::FishingRod: fwd = 0.45f; rgh = 0.20f; dwn = 0.15f; break;
                case ProjKind::WindCharge: fwd = 0.40f; rgh = 0.15f; dwn = 0.12f; break;
                case ProjKind::Firework: fwd = 0.50f; rgh = 0.18f; dwn = 0.16f; break;
                case ProjKind::IceBall: fwd = 0.42f; rgh = 0.16f; dwn = 0.12f; break;
                default: break;
            }
        }
        pos.x = eye.x + dir.x * fwd + right.x * rgh + worldUp.x * (-dwn);
        pos.y = eye.y + dir.y * fwd + right.y * rgh + worldUp.y * (-dwn);
        pos.z = eye.z + dir.z * fwd + right.z * rgh + worldUp.z * (-dwn);
    }
    result.points.reserve(128);
    result.points.push_back(pos);

    int maxSteps = g_ptp ? g_ptp->m_trajectoryMaxSteps : 100;
    maxSteps = std::clamp(maxSteps, 10, 300);

    // Prepare nearby actors for entity test
    bettertools::sdk::NearbyActors nearby{static_cast<bettertools::sdk::Actor*>(localPlayer), Vec3{64,64,64}, 1};
    // we will iterate each step for entity test

    for (int step = 0; step < maxSteps; ++step) {
        Vec3 nextPos;
        Vec3 curVel = vel;
        if (phys.posDragAccel) {
            // Arrow style: Position, Drag, Accel
            nextPos = {pos.x + curVel.x, pos.y + curVel.y, pos.z + curVel.z};
            // update vel for next iteration
            vel.x *= phys.drag;
            vel.y *= phys.drag;
            vel.z *= phys.drag;
            vel.y -= phys.gravity;
        } else {
            // Throwable: Accel, Drag, Position
            curVel.y -= phys.gravity;
            curVel.x *= phys.drag;
            curVel.y *= phys.drag;
            curVel.z *= phys.drag;
            nextPos = {pos.x + curVel.x, pos.y + curVel.y, pos.z + curVel.z};
            vel = curVel;
        }

        // Check for entity hit along segment pos->nextPos, find closest
        float bestT = 2.0f;
        AABB bestBox{};
        Vec3 bestHit{};
        bool foundEntity = false;
        for (auto& e : nearby.entries()) {
            void* actor = e.actor;
            if (!actor || actor == localPlayer) continue;
            if (s_isInvisible && s_isInvisible(actor)) continue;
            // Ignore own projectile that just spawned very close to start (within 1.2 blocks)
            {
                AABB tmp{}; if (getActorAABBSimple(actor, tmp)) {
                    Vec3 c{(tmp.min.x+tmp.max.x)*0.5f, (tmp.min.y+tmp.max.y)*0.5f, (tmp.min.z+tmp.max.z)*0.5f};
                    float dx=c.x-eye.x, dy=c.y-eye.y, dz=c.z-eye.z;
                    if (dx*dx+dy*dy+dz*dz < 1.44f) continue; // 1.2^2
                }
            }
            // optional: only living + players? Check categories maybe
            // We will treat all non-local actors as potential targets
            // But filter by category if possible: hasCategory bit 2 = mob, 1=player
            // For now accept all with valid AABB
            AABB box{};
            if (!getActorAABBSimple(actor, box)) continue;
            // inflate for throwable (0.3) per Java behavior
            bool throwable = !phys.posDragAccel;
            AABB inflated = inflateAABB(box, throwable ? 0.3f : 0.0f);
            float t; Vec3 hit;
            if (segmentVsAABB(pos, nextPos, inflated, t, hit)) {
                if (t < bestT) {
                    bestT = t;
                    bestBox = box;
                    bestHit = hit;
                    foundEntity = true;
                }
            }
        }

        // Check block hit along segment
        BlockPos bHit{};
        Vec3 bHitPos{};
        bool foundBlock = firstSolidBetween(pos, nextPos, region, bHit, bHitPos);
        float blockT = 2.0f;
        if (foundBlock) {
            // approximate t for block by distance along segment
            float segLen = std::sqrt((nextPos.x-pos.x)*(nextPos.x-pos.x) + (nextPos.y-pos.y)*(nextPos.y-pos.y) + (nextPos.z-pos.z)*(nextPos.z-pos.z));
            if (segLen > 1e-6f) {
                float d = std::sqrt((bHitPos.x-pos.x)*(bHitPos.x-pos.x) + (bHitPos.y-pos.y)*(bHitPos.y-pos.y) + (bHitPos.z-pos.z)*(bHitPos.z-pos.z));
                blockT = d / segLen;
            } else blockT = 0.0f;
        }

        // Decide which hit is closer
        if (foundEntity && (!foundBlock || bestT <= blockT)) {
            result.points.push_back(bestHit);
            result.hitEntity = true;
            result.hitEntityBox = bestBox;
            result.hitPos = bestHit;
            break;
        }
        if (foundBlock) {
            result.points.push_back(bHitPos);
            result.hitBlock = true;
            result.hitBlockPos = bHit;
            result.hitPos = bHitPos;
            break;
        }

        // No hit, continue
        result.points.push_back(nextPos);
        pos = nextPos;

        // Stop if falling below world bottom or very slow and falling
        if (pos.y < -64.0f || pos.y > 512.0f) break;
        if (std::abs(vel.x) < 1e-4f && std::abs(vel.y) < 1e-4f && std::abs(vel.z) < 1e-4f) break;
        // Also stop if velocity near zero and falling
        if (step > 20 && vel.y < -3.0f && pos.y < 0) {
            // could continue but limit
        }
    }

    return result;
}

// ---------------------------------------------------------------------------
// Rendering
// ---------------------------------------------------------------------------

static bool isActorUsingItemPolled(void* actor) {
    if (!actor || reinterpret_cast<std::uintptr_t>(actor) < 0x1000) return false;
    // Discovered via libminecraftpe.so 0xccb2890 / 0xcd26c6c:
    // ActorDataFlagComponent flag #22 (w4=0x16, hash 0xc67426f3) stored via [[actor+0x58]+0xb8]
    // Safe poll with validation; fallback to false -> timer handles ghost
    void* compPtr = *reinterpret_cast<void**>(reinterpret_cast<char*>(actor) + 0x58);
    if (!compPtr || reinterpret_cast<std::uintptr_t>(compPtr) < 0x1000) return false;
    // Validate readable range (basic heuristic: high bit not set for kernel addresses)
    if (reinterpret_cast<std::uintptr_t>(compPtr) > 0x7FFFFFFFFFFFu) return false;
    std::uint8_t direct = *reinterpret_cast<std::uint8_t*>(reinterpret_cast<char*>(compPtr) + 0xb8);
    if (direct) return true;
    std::uint8_t* base = reinterpret_cast<std::uint8_t*>(compPtr) + 0xb8;
    std::uint8_t packed = base[22 / 8];
    return (packed & (1u << (22 % 8))) != 0;
}

static void renderWorldOverlay(void* levelRenderer, void* screenContext) {
    if (!g_ptp || !g_ptp->enabled) return;
    // Ghost fix: quick tap must vanish quickly (120ms) not 600ms
    if (s_isDrawingBow) {
        auto now = Clock::now();
        double sinceUseMs = std::chrono::duration<double, std::milli>(now - s_lastUseItem).count();
        double holdMs = std::chrono::duration<double, std::milli>(now - s_drawStart).count();
        if (sinceUseMs > 10000) s_isDrawingBow = false;
        else if (holdMs < 300 && sinceUseMs > 120) s_isDrawingBow = false; // was 400/600 -> now 300/120
        else if (sinceUseMs > 800 && holdMs < 800) s_isDrawingBow = false; // mid tap also
    }
    if (!s_tessBegin || !s_tessColor || !s_tessVertex || !s_renderMesh || !s_getLocalPlayer) return;
    if (!levelRenderer || !screenContext) return;
    if (reinterpret_cast<std::uintptr_t>(levelRenderer) < 0x1000 || reinterpret_cast<std::uintptr_t>(screenContext) < 0x1000) return;

    auto* client = static_cast<bettertools::sdk::ClientInstance*>(bettertools::core::gamehooks::clientInstance());
    if (!client || client->levelRenderer() != levelRenderer) return;
    void* localPlayer = s_getLocalPlayer(client);
    if (!localPlayer || reinterpret_cast<std::uintptr_t>(localPlayer) < 0x1000) return;

    // Check held item
    std::string rawId = getHeldRawId(localPlayer);
    ProjKind kind = classifyItem(rawId);
    if (kind == ProjKind::None) {
        // Reset drawing if switched away from bow
        s_isDrawingBow = false;
        return;
    }
    if (!shouldShowForKind(kind)) return;
    // Poll refinement: if actor clearly not usingItem, kill ghost instantly
    if (kind == ProjKind::Bow && s_isDrawingBow) {
        bool poll = isActorUsingItemPolled(localPlayer);
        if (poll) {
            s_lastUseItem = Clock::now(); // keep alive while truly drawing
        } else {
            auto since = std::chrono::duration<double, std::milli>(Clock::now() - s_lastUseItem).count();
            if (since > 80) s_isDrawingBow = false; // immediate ghost kill after release
        }
    }
    // Only gate Bow (not Crossbow/Trident) to avoid crossbow always disappearing when not actively pressing Use
    if (g_ptp->m_bowOnlyWhenDrawing && kind == ProjKind::Bow && !s_isDrawingBow) return;

    // Get camera
    std::uintptr_t lrp = *reinterpret_cast<std::uintptr_t*>(reinterpret_cast<std::uintptr_t>(levelRenderer) + bettertools::sdk::offsets::LevelRenderer::mLevelRendererPlayer);
    if (lrp < 0x1000) return;
    float camX = *reinterpret_cast<float*>(lrp + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos);
    float camY = *reinterpret_cast<float*>(lrp + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos + 4);
    float camZ = *reinterpret_cast<float*>(lrp + bettertools::sdk::offsets::LevelRendererPlayer::mCamPos + 8);
    Vec3 camera{camX, camY, camZ};
    if (!std::isfinite(camera.x) || !std::isfinite(camera.y) || !std::isfinite(camera.z)) return;
    Vec3 simEye = camera;
    // Third-person detection without risky GetPerspective call: if camera distance from player > 3, use player pos
    {
        AABB pab{};
        if (getActorAABBSimple(localPlayer, pab)) {
            Vec3 playerCenter{(pab.min.x + pab.max.x)*0.5f, pab.min.y + 0.9f, (pab.min.z + pab.max.z)*0.5f};
            float dx = camera.x - playerCenter.x;
            float dy = camera.y - playerCenter.y;
            float dz = camera.z - playerCenter.z;
            float dist2 = dx*dx + dy*dy + dz*dz;
            if (dist2 > 4.0f) { // >2 blocks away => third person
                simEye = {(pab.min.x + pab.max.x)*0.5f, pab.min.y + 1.62f, (pab.min.z + pab.max.z)*0.5f};
            }
        }
    }

    // Get player rotation
    // Actor rotation is stored as Vec2 at mActorRotationComponent offset 0
    void* rotComp = nullptr;
    {
        std::uintptr_t addr = reinterpret_cast<std::uintptr_t>(localPlayer);
        rotComp = *reinterpret_cast<void**>(addr + bettertools::sdk::offsets::Actor::mActorRotationComponent);
    }
    Vec2 rot{0,0};
    if (rotComp) rot = *reinterpret_cast<Vec2*>(rotComp);
    else {
        // try SDK wrapper
        auto* p = reinterpret_cast<bettertools::sdk::Actor*>(localPlayer);
        rot = p->rotation();
    }

    void* region = client->region();

    TrajectoryResult traj = simulate(simEye, rot, kind, region, localPlayer);
    if (traj.points.size() < 2) return;

    // Prepare tessellator
    std::uintptr_t tessPtr = *reinterpret_cast<std::uintptr_t*>(reinterpret_cast<std::uintptr_t>(screenContext) + bettertools::sdk::offsets::ScreenContext::mTessellator);
    if (tessPtr < 0x1000) return;
    void* tess = reinterpret_cast<void*>(tessPtr);
    void* mat = bettertools::core::selectionBoxMaterial(reinterpret_cast<void*>(lrp));
    if (!mat) return;
    bettertools::core::ScopedShaderColor shaderColor(screenContext);
    if (!shaderColor) return;

    // Colors
    double seconds = std::chrono::duration<double>(Clock::now() - kStartTime).count();
    float animSpeed = std::clamp(g_ptp->m_trajectoryAnimationSpeed, 0.05f, 1.0f);
    std::uint32_t baseTrajColor = g_ptp->m_trajectoryColor;
    if (g_ptp->m_trajectoryRainbow) baseTrajColor = (baseTrajColor & 0xFF000000u) | blockoutline::animatedRgb(baseTrajColor, true, seconds, animSpeed);
    float pulse = blockoutline::pulseMultiplier(g_ptp->m_trajectoryPulse, seconds, animSpeed);
    float trajOpacity = std::clamp(g_ptp->m_trajectoryOpacity, 0.0f, 1.0f) * pulse;
    std::uint32_t trajColor = withAlpha(baseTrajColor, trajOpacity);

    std::uint32_t hitColor = withAlpha(g_ptp->m_hitHighlightColor, std::clamp(g_ptp->m_hitHighlightOpacity, 0.0f, 1.0f) * pulse);
    std::uint32_t entityColor = withAlpha(g_ptp->m_entityHighlightColor, std::clamp(g_ptp->m_entityHighlightOpacity, 0.0f, 1.0f) * pulse);

    struct Line { Vec3 a; Vec3 b; std::uint32_t col; };
    std::array<Line, 1024> lines{};
    std::size_t lineCount = 0;

    auto flush = [&](bool isThickPass) {
        if (lineCount == 0) return;
        // Determine if we need thick pass
        // We do two passes logic outside, but this flush handles one pass type
        // Caller decides which color handling
    };

    auto addLine = [&](Vec3 a, Vec3 b, std::uint32_t col) {
        if (lineCount >= lines.size()) {
            // flush immediately with current thickness logic? Simpler: draw and reset
            // We'll handle overflow by drawing
        }
        lines[lineCount++] = {a,b,col};
    };

    // Build trajectory lines (with optional distance fade)
    if (g_ptp->m_trajectory) {
        size_t n = traj.points.size();
        for (size_t i = 0; i + 1 < n; ++i) {
            std::uint32_t col = trajColor;
            if (g_ptp->m_trajectoryFade && n > 2) {
                float t = static_cast<float>(i) / static_cast<float>(n - 2); // 0 at start, 1 at end
                float fade = std::clamp(g_ptp->m_trajectoryFadePower, 0.0f, 1.0f);
                float baseAlpha = ((col >> 24) & 255) / 255.0f;
                float fadedAlpha = baseAlpha * (1.0f - t * fade);
                col = (col & 0x00FFFFFFu) | (static_cast<std::uint32_t>(fadedAlpha * 255.0f) << 24);
            }
            addLine(traj.points[i], traj.points[i+1], col);
        }
    }

    // Hit block highlight
    if (traj.hitBlock && g_ptp->m_hitHighlight) {
        BlockPos bp = traj.hitBlockPos;
        blockoutline::Box b = blockoutline::makeBlockBox(bp, g_ptp->m_hitHighlightExpand);
        auto edges = blockoutline::boxEdges(b);
        for (auto& e : edges) addLine(e.from, e.to, hitColor);
    }
    // Entity highlight
    if (traj.hitEntity && g_ptp->m_entityHighlight) {
        AABB box = traj.hitEntityBox;
        // expand a little
        float exp = g_ptp->m_hitHighlightExpand;
        box.min.x -= exp; box.min.y -= exp; box.min.z -= exp;
        box.max.x += exp; box.max.y += exp; box.max.z += exp;
        // 12 edges
        Vec3 mn = box.min, mx = box.max;
        // bottom 4
        addLine({mn.x, mn.y, mn.z}, {mx.x, mn.y, mn.z}, entityColor);
        addLine({mx.x, mn.y, mn.z}, {mx.x, mn.y, mx.z}, entityColor);
        addLine({mx.x, mn.y, mx.z}, {mn.x, mn.y, mx.z}, entityColor);
        addLine({mn.x, mn.y, mx.z}, {mn.x, mn.y, mn.z}, entityColor);
        // top 4
        addLine({mn.x, mx.y, mn.z}, {mx.x, mx.y, mn.z}, entityColor);
        addLine({mx.x, mx.y, mn.z}, {mx.x, mx.y, mx.z}, entityColor);
        addLine({mx.x, mx.y, mx.z}, {mn.x, mx.y, mx.z}, entityColor);
        addLine({mn.x, mx.y, mx.z}, {mn.x, mx.y, mn.z}, entityColor);
        // vertical
        addLine({mn.x, mn.y, mn.z}, {mn.x, mx.y, mn.z}, entityColor);
        addLine({mx.x, mn.y, mn.z}, {mx.x, mx.y, mn.z}, entityColor);
        addLine({mx.x, mn.y, mx.z}, {mx.x, mx.y, mx.z}, entityColor);
        addLine({mn.x, mn.y, mx.z}, {mn.x, mx.y, mx.z}, entityColor);
    }

    if (lineCount == 0) return;

    auto draw = [&](bool thick) {
        if (lineCount == 0) return;
        s_tessBegin(tess, nullptr, thick ? 1 : 4, static_cast<int>(lineCount * (thick ? 8 : 2)), 0);
        std::uint32_t prev = 0;
        bool first = true;
        auto emit = [&](Vec3 p) {
            s_tessVertex(tess, p.x - camX, p.y - camY, p.z - camZ);
        };
        for (size_t i = 0; i < lineCount; ++i) {
            auto& l = lines[i];
            if (first || l.col != prev) {
                float a = ((l.col >> 24) & 255) / 255.0f;
                s_tessColor(tess, ((l.col >> 16) & 255)/255.0f, ((l.col>>8)&255)/255.0f, (l.col&255)/255.0f, a);
                prev = l.col; first=false;
            }
            if (thick) {
                float hw = 0.0f;
                if ((l.col & 0x00FFFFFFu) == (trajColor & 0x00FFFFFFu)) hw = std::clamp(g_ptp->m_trajectoryThickness, 0.5f, 12.0f) * 0.005f;
                else if (l.col == hitColor) hw = std::clamp(g_ptp->m_hitHighlightThickness, 0.5f, 12.0f) * 0.005f;
                else hw = std::clamp(g_ptp->m_hitHighlightThickness, 0.5f, 12.0f) * 0.005f;
                if (hw < 0.001f) hw = 0.001f;
                for (Vec3 p : bettertools::hitbox::ribbon(l.a, l.b, camera, hw)) emit(p);
            } else {
                emit(l.a);
                emit(l.b);
            }
        }
        alignas(8) char meshData[bettertools::sdk::offsets::OverlayMesh::RenderMeshDataSize]{};
        s_renderMesh(screenContext, tess, mat, meshData);
    };

    bool needThick = g_ptp->m_trajectoryThickness > 1.0f || g_ptp->m_hitHighlightThickness > 1.0f;
    if (needThick) draw(true);
    draw(false);
}

// ---------------------------------------------------------------------------
// Module lifecycle
// ---------------------------------------------------------------------------

ProjectileTrajectoryModule::ProjectileTrajectoryModule()
    : Module("Projectile Trajectory", "Shows projectile landing preview (PTP) like Java Modrinth PTP for bows, pearls, snowballs, eggs, potions, exp bottles and tridents.") {
    g_ptp = this;
}

ProjectileTrajectoryModule::~ProjectileTrajectoryModule() {
    if (g_ptp == this) g_ptp = nullptr;
}

void ProjectileTrajectoryModule::onInit() {
    using namespace bettertools::memory;
    s_tessBegin = reinterpret_cast<TessBegin>(resolve(SignatureId::TessellatorBegin));
    s_tessColor = reinterpret_cast<TessColor>(resolve(SignatureId::TessellatorColor));
    s_tessVertex = reinterpret_cast<TessVertex>(resolve(SignatureId::TessellatorVertex));
    s_renderMesh = reinterpret_cast<RenderMesh>(resolve(SignatureId::MeshHelpersRenderMeshImmediately2));
    s_getLocalPlayer = reinterpret_cast<Getter>(resolve(SignatureId::ClientInstanceGetLocalPlayer));
    s_isSolid = reinterpret_cast<decltype(s_isSolid)>(resolve(SignatureId::BlockSourceIsSolidBlockingBlock));
    s_getCarriedItem = reinterpret_cast<GetCarriedItemFn>(resolve(SignatureId::PlayerGetCarriedItem));
    s_getRawNameId = reinterpret_cast<GetRawNameFn>(resolve(SignatureId::ItemStackBaseGetRawNameId));
    s_isPlayer = reinterpret_cast<decltype(s_isPlayer)>(resolve(SignatureId::ActorIsPlayer));
    s_isInvisible = reinterpret_cast<decltype(s_isInvisible)>(resolve(SignatureId::ActorIsInvisible));
    bettertools::sdk::NearbyActors::initialize();
    // Track bow drawing via GameMode UseItem events (works for mouse+touch).
    // UseItem fires once on press; release is detected via Attack / UseItemOn / Interact / destroy-block hooks.
    bettertools::events::bus().subscribe<bettertools::events::GameModeActionEvent>([](auto& ev){
        using GA = bettertools::events::GameModeAction;
        if (ev.action == GA::UseItem) {
            if (!s_isDrawingBow) s_drawStart = Clock::now();
            s_isDrawingBow = true;
            s_lastUseItem = Clock::now();
        }
        // Any of these indicate the player released / cancelled the use action
        if (ev.action == GA::Attack || ev.action == GA::UseItemOn || ev.action == GA::UseItemAsAttack ||
            ev.action == GA::StartDestroyBlock || ev.action == GA::StopDestroyBlock || ev.action == GA::Interact) {
            s_isDrawingBow = false;
        }
    });
    // Hotbar/inventory change cancels bow draw (prevents ghost when switching items)
    bettertools::events::bus().subscribe<bettertools::events::ContainerSlotSelectedEvent>([](auto&){ s_isDrawingBow = false; });
    bettertools::events::bus().subscribe<bettertools::events::MouseInputEvent>([](auto& ev){
        if (ev.button == 0 || ev.button == 1) {
            if (ev.down && !s_isDrawingBow) s_drawStart = Clock::now();
            if (ev.down) {
                s_isDrawingBow = true;
                s_lastUseItem = Clock::now();
            } else {
                s_isDrawingBow = false;
            }
        }
    });
}

bool ProjectileTrajectoryModule::onMouseEvent(int button, bool isDown) {
    if (button == 1 || button == 0) {
        if (isDown && !s_isDrawingBow) s_drawStart = Clock::now();
        s_isDrawingBow = isDown;
        if (isDown) s_lastUseItem = Clock::now();
        return false;
    }
    return false;
}

void ProjectileTrajectoryModule::onEnable() {
    bettertools::core::worldrender::subscribe(bettertools::core::worldrender::Phase::After, renderWorldOverlay);
}
void ProjectileTrajectoryModule::onDisable() {
    s_isDrawingBow = false;
}

void ProjectileTrajectoryModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    m_enabledBow = j.value("m_enabledBow", m_enabledBow);
    m_enabledCrossbow = j.value("m_enabledCrossbow", m_enabledCrossbow);
    m_enabledTrident = j.value("m_enabledTrident", m_enabledTrident);
    m_enabledSnowball = j.value("m_enabledSnowball", m_enabledSnowball);
    m_enabledEgg = j.value("m_enabledEgg", m_enabledEgg);
    m_enabledEnderPearl = j.value("m_enabledEnderPearl", m_enabledEnderPearl);
    m_enabledPotion = j.value("m_enabledPotion", m_enabledPotion);
    m_enabledExpBottle = j.value("m_enabledExpBottle", m_enabledExpBottle);
    m_enabledFishingRod = j.value("m_enabledFishingRod", m_enabledFishingRod);
    m_enabledWindCharge = j.value("m_enabledWindCharge", m_enabledWindCharge);
    m_enabledFirework = j.value("m_enabledFirework", m_enabledFirework);
    m_enabledIceBall = j.value("m_enabledIceBall", m_enabledIceBall);

    m_trajectory = j.value("m_trajectory", m_trajectory);
    auto readFloat = [&](const char* key, float& dst, float mn, float mx){
        float v = j.value(key, dst);
        if (std::isfinite(v)) dst = std::clamp(v, mn, mx);
    };
    readFloat("m_trajectoryThickness", m_trajectoryThickness, 0.5f, 12.0f);
    readFloat("m_trajectoryOpacity", m_trajectoryOpacity, 0.0f, 1.0f);
    readFloat("m_trajectoryAnimationSpeed", m_trajectoryAnimationSpeed, 0.05f, 1.0f);
    m_trajectoryRainbow = j.value("m_trajectoryRainbow", m_trajectoryRainbow);
    m_trajectoryPulse = j.value("m_trajectoryPulse", m_trajectoryPulse);
    m_trajectoryFromHand = j.value("m_trajectoryFromHand", m_trajectoryFromHand);
    readFloat("m_handForward", m_handForward, -1.0f, 2.0f);
    readFloat("m_handRight", m_handRight, -1.0f, 2.0f);
    readFloat("m_handDown", m_handDown, -1.0f, 2.0f);
    m_throwableFromEye = j.value("m_throwableFromEye", m_throwableFromEye);
    m_muzzleFromHand = j.value("m_muzzleFromHand", m_muzzleFromHand);
    m_trajectoryFade = j.value("m_trajectoryFade", m_trajectoryFade);
    readFloat("m_trajectoryFadePower", m_trajectoryFadePower, 0.0f, 1.0f);
    if (j.contains("m_trajectoryMaxSteps") && j["m_trajectoryMaxSteps"].is_number()) {
        int v = j["m_trajectoryMaxSteps"].get<int>();
        m_trajectoryMaxSteps = std::clamp(v, 10, 300);
    }
    if (j.contains("m_trajectoryColor") && j["m_trajectoryColor"].is_string()) {
        m_trajectoryColor = parseHexColor(j["m_trajectoryColor"].get<std::string>(), m_trajectoryColor);
    }

    m_hitHighlight = j.value("m_hitHighlight", m_hitHighlight);
    readFloat("m_hitHighlightThickness", m_hitHighlightThickness, 0.5f, 12.0f);
    readFloat("m_hitHighlightOpacity", m_hitHighlightOpacity, 0.0f, 1.0f);
    readFloat("m_hitHighlightExpand", m_hitHighlightExpand, 0.0f, 0.05f);
    if (j.contains("m_hitHighlightColor") && j["m_hitHighlightColor"].is_string())
        m_hitHighlightColor = parseHexColor(j["m_hitHighlightColor"].get<std::string>(), m_hitHighlightColor);

    m_entityHighlight = j.value("m_entityHighlight", m_entityHighlight);
    readFloat("m_entityHighlightOpacity", m_entityHighlightOpacity, 0.0f, 1.0f);
    if (j.contains("m_entityHighlightColor") && j["m_entityHighlightColor"].is_string())
        m_entityHighlightColor = parseHexColor(j["m_entityHighlightColor"].get<std::string>(), m_entityHighlightColor);

    readFloat("m_bowPower", m_bowPower, 0.1f, 10.0f);
    readFloat("m_crossbowPower", m_crossbowPower, 0.1f, 10.0f);
    readFloat("m_tridentPower", m_tridentPower, 0.1f, 10.0f);
    readFloat("m_throwPower", m_throwPower, 0.1f, 10.0f);
    readFloat("m_enderPearlPower", m_enderPearlPower, 0.1f, 10.0f);
    readFloat("m_potionPower", m_potionPower, 0.1f, 10.0f);
    readFloat("m_expBottlePower", m_expBottlePower, 0.1f, 10.0f);
    readFloat("m_fishingRodPower", m_fishingRodPower, 0.1f, 10.0f);
    readFloat("m_windChargePower", m_windChargePower, 0.1f, 10.0f);
    readFloat("m_fireworkPower", m_fireworkPower, 0.1f, 10.0f);
    readFloat("m_iceBallPower", m_iceBallPower, 0.1f, 10.0f);
    readFloat("m_gravityMultiplier", m_gravityMultiplier, 0.1f, 3.0f);
    m_bowOnlyWhenDrawing = j.value("m_bowOnlyWhenDrawing", m_bowOnlyWhenDrawing);
}

void ProjectileTrajectoryModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    j["m_enabledBow"] = m_enabledBow;
    j["m_enabledCrossbow"] = m_enabledCrossbow;
    j["m_enabledTrident"] = m_enabledTrident;
    j["m_enabledSnowball"] = m_enabledSnowball;
    j["m_enabledEgg"] = m_enabledEgg;
    j["m_enabledEnderPearl"] = m_enabledEnderPearl;
    j["m_enabledPotion"] = m_enabledPotion;
    j["m_enabledExpBottle"] = m_enabledExpBottle;
    j["m_enabledFishingRod"] = m_enabledFishingRod;
    j["m_enabledWindCharge"] = m_enabledWindCharge;
    j["m_enabledFirework"] = m_enabledFirework;
    j["m_enabledIceBall"] = m_enabledIceBall;

    j["m_trajectory"] = m_trajectory;
    j["m_trajectoryThickness"] = m_trajectoryThickness;
    j["m_trajectoryOpacity"] = m_trajectoryOpacity;
    j["m_trajectoryMaxSteps"] = m_trajectoryMaxSteps;
    j["m_trajectoryColor"] = toHexColor(m_trajectoryColor);
    j["m_trajectoryRainbow"] = m_trajectoryRainbow;
    j["m_trajectoryPulse"] = m_trajectoryPulse;
    j["m_trajectoryAnimationSpeed"] = m_trajectoryAnimationSpeed;
    j["m_trajectoryFromHand"] = m_trajectoryFromHand;
    j["m_handForward"] = m_handForward;
    j["m_handRight"] = m_handRight;
    j["m_handDown"] = m_handDown;
    j["m_throwableFromEye"] = m_throwableFromEye;
    j["m_muzzleFromHand"] = m_muzzleFromHand;
    j["m_trajectoryFade"] = m_trajectoryFade;
    j["m_trajectoryFadePower"] = m_trajectoryFadePower;

    j["m_hitHighlight"] = m_hitHighlight;
    j["m_hitHighlightThickness"] = m_hitHighlightThickness;
    j["m_hitHighlightOpacity"] = m_hitHighlightOpacity;
    j["m_hitHighlightExpand"] = m_hitHighlightExpand;
    j["m_hitHighlightColor"] = toHexColor(m_hitHighlightColor);

    j["m_entityHighlight"] = m_entityHighlight;
    j["m_entityHighlightOpacity"] = m_entityHighlightOpacity;
    j["m_entityHighlightColor"] = toHexColor(m_entityHighlightColor);

    j["m_bowPower"] = m_bowPower;
    j["m_crossbowPower"] = m_crossbowPower;
    j["m_tridentPower"] = m_tridentPower;
    j["m_throwPower"] = m_throwPower;
    j["m_enderPearlPower"] = m_enderPearlPower;
    j["m_potionPower"] = m_potionPower;
    j["m_expBottlePower"] = m_expBottlePower;
    j["m_fishingRodPower"] = m_fishingRodPower;
    j["m_windChargePower"] = m_windChargePower;
    j["m_fireworkPower"] = m_fireworkPower;
    j["m_iceBallPower"] = m_iceBallPower;
    j["m_gravityMultiplier"] = m_gravityMultiplier;
    j["m_bowOnlyWhenDrawing"] = m_bowOnlyWhenDrawing;
}
