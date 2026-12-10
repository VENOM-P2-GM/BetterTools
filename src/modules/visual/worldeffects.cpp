#include "worldeffects.hpp"
#include "HitboxGeometry.hpp"
#include "core/GameHooks.hpp"
#include "core/HitFeedback.hpp"
#include "core/RenderState.hpp"
#include "core/WorldRenderPass.hpp"
#include "sdk/world/NearbyActors.hpp"
#include <bettertools/events/EventBus.hpp>
#include <bettertools/sdk/client/ClientInstance.hpp>
#include <array>
#include <chrono>
#include <cstdio>
#include <numbers>
#include <vector>

namespace {
using namespace bettertools;
using namespace bettertools::hitbox;
using Clock = std::chrono::steady_clock;
using Kind = WorldEffectModule::Kind;
using Settings = WorldEffectModule::Settings;
constexpr float Pi = std::numbers::pi_v<float>;
constexpr char CircleStyles[] = ",Circle,Square,Star,Triangle,Diamond,Pentagon,Hexagon,Octagon,Four Point Star,Six Point Star,Heart,Flower,Gear";
constexpr char WingStyles[] = ",Dragon,Angel,Demon,Bat,Butterfly,Phoenix,Fairy,Demon Wings,Vampire Bat,Red Bat";
WorldEffectModule* jump = nullptr;
WorldEffectModule* damage = nullptr;
WorldEffectModule* wings = nullptr;

struct Ring { Box box; Clock::time_point start; sdk::Actor* target = nullptr; };
struct State {
    sdk::Player* player = nullptr;
    sdk::Level* level = nullptr;
    sdk::Dimension* dimension = nullptr;
    Clock::time_point lastTick;
    Box playerBox{};
    Sample playerSample;
    float yaw = 0, motion = 0;
    int vertical = 0, stable = 0, hurt = 0;
    std::vector<Ring> jumps, hits;
};
State state;
std::mutex stateMutex;

bool active(const WorldEffectModule* module) { return module && module->enabled; }
Box boxOf(sdk::Actor* actor) { const auto box = actor->bounds(); return {box.min, box.max}; }
bool valid(Box box) {
    return std::isfinite(squared(box.min)) && std::isfinite(squared(box.max)) &&
           box.max.x > box.min.x && box.max.y > box.min.y && box.max.z > box.min.z;
}
Vec3 feet(Box box) { return {(box.min.x + box.max.x) * 0.5f, box.min.y, (box.min.z + box.max.z) * 0.5f}; }
float seconds(Clock::duration duration) { return std::chrono::duration<float>(duration).count(); }
double timeAt(Clock::time_point now) { return std::chrono::duration<double>(now.time_since_epoch()).count(); }

void addRing(std::vector<Ring>& rings, Box box, Clock::time_point now, sdk::Actor* target = nullptr) {
    if (rings.size() >= 24) rings.erase(rings.begin());
    rings.push_back({box, now, target});
}

void confirmedHit(sdk::Actor* actor) {
    const Settings config = damage->settings();
    const auto isPlayer = reinterpret_cast<bool (*)(void*)>(memory::resolve(memory::SignatureId::ActorIsPlayer));
    const bool player = isPlayer && isPlayer(actor);
    if (player ? !config.showPlayers : (!config.showMobs || !actor->hasCategory(2))) return;
    const auto box = boxOf(actor);
    if (!valid(box)) return;
    std::lock_guard lock(stateMutex);
    if (state.level == actor->level() && state.dimension == actor->dimension()) {
        addRing(state.hits, box, Clock::now(), actor);
    }
}

void tick(events::LocalPlayerTickEvent& event) {
    if (!active(jump) && !active(damage) && !active(wings)) return;
    const auto now = Clock::now();
    auto* player = event.player;
    std::lock_guard lock(stateMutex);
    if (!player) { state = {}; return; }
    const auto box = boxOf(player);
    if (!valid(box)) { state = {}; return; }
    const auto delta = sub(feet(box), feet(state.playerBox));
    const bool fresh = player == state.player && player->level() == state.level &&
        player->dimension() == state.dimension && now - state.lastTick < std::chrono::milliseconds(300) && squared(delta) < 16;
    const int hurt = player->hurtTime();
    if (!fresh) {
        state = {};
        state.player = player;
        state.level = player->level();
        state.dimension = player->dimension();
    } else {
        const int vertical = (delta.y > 0.03f) - (delta.y < -0.03f);
        if (active(jump) && state.stable >= 2 && vertical != 0) addRing(state.jumps, state.playerBox, now);
        if (active(jump) && vertical == 0 && state.vertical < 0) addRing(state.jumps, box, now);
        state.stable = vertical == 0 ? std::min(3, state.stable + 1) : 0;
        state.vertical = vertical;
        const float speed = std::sqrt(delta.x * delta.x + delta.z * delta.z);
        state.motion = std::lerp(state.motion, std::clamp(speed * 3 + std::abs(delta.y), 0.0f, 1.0f), 0.22f);
        if (active(damage) && hurt > state.hurt) addRing(state.hits, box, now, player);
    }
    state.lastTick = now;
    state.playerBox = box;
    state.yaw = player->rotation().y;
    state.hurt = hurt;
    if (active(jump)) std::erase_if(state.jumps, [&](const Ring& r) { return seconds(now - r.start) >= jump->settings().effectDuration; });
    if (!active(damage)) return;
    const auto duration = damage->settings().effectDuration;
    std::erase_if(state.hits, [&](const Ring& r) { return seconds(now - r.start) >= duration; });
    if (state.hits.empty()) return;
    sdk::NearbyActors nearby(player, {20, 20, 20}, 1);
    for (auto& ring : state.hits) {
        if (ring.target == player) { ring.box = box; continue; }
        const auto found = std::ranges::find(nearby.entries(), ring.target, &sdk::DistanceSortedActor::actor);
        if (found != nearby.entries().end() && found->actor->dimension() == state.dimension) {
            const auto next = boxOf(found->actor);
            if (valid(next)) ring.box = next;
        } else ring.target = nullptr;
    }
}

struct Vertex { Vec3 point; sdk::Color color; };
using Mesh = std::vector<Vertex>;
using Begin = void (*)(void*, void*, int, int, int);
using Color = void (*)(void*, float, float, float, float);
using Emit = void (*)(void*, float, float, float);
using Draw = void (*)(void*, void*, void*, void*);

void draw(void* context, void* tess, void* material, Vec3 camera, const Mesh& mesh, int mode) {
    if (mesh.empty()) return;
    using memory::SignatureId;
    const auto begin = reinterpret_cast<Begin>(memory::resolve(SignatureId::TessellatorBegin));
    const auto color = reinterpret_cast<Color>(memory::resolve(SignatureId::TessellatorColor));
    const auto emit = reinterpret_cast<Emit>(memory::resolve(SignatureId::TessellatorVertex));
    const auto drawMesh = reinterpret_cast<Draw>(memory::resolve(SignatureId::MeshHelpersRenderMeshImmediately2));
    if (!begin || !color || !emit || !drawMesh) return;
    begin(tess, nullptr, mode, static_cast<int>(mesh.size()), 0);
    for (const auto& vertex : mesh) {
        auto p = sub(vertex.point, camera);
        const auto c = vertex.color;
        color(tess, c.r, c.g, c.b, c.a);
        emit(tess, p.x, p.y, p.z);
    }
    alignas(8) std::byte data[sdk::offsets::OverlayMesh::RenderMeshDataSize]{};
    drawMesh(context, tess, material, data);
}

sdk::Color tint(Settings config, float fade, float time) {
    const auto c = config.color;
    sdk::Color result{((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f,
                      ((c >> 24) & 255) / 255.0f * fade};
    if (config.rainbow) {
        const float phase = time * config.rainbowSpeed * 2 * Pi;
        result.r = 0.5f + 0.5f * std::cos(phase);
        result.g = 0.5f + 0.5f * std::cos(phase - 2 * Pi / 3);
        result.b = 0.5f + 0.5f * std::cos(phase + 2 * Pi / 3);
    }
    return result;
}

Vec3 shape(float angle, float radius, int style) {
    constexpr std::array<int, 8> sides{0, 4, 0, 3, 4, 5, 6, 8};
    if (style < int(sides.size()) && sides[style]) {
        const float sector = 2 * Pi / sides[style];
        const float rotation = style == 1 ? Pi / 4 : 0;
        const float local = std::remainder(angle - rotation, sector);
        radius *= std::cos(sector / 2) / std::cos(local);
    } else if (style == 10) {
        const float s = std::sin(angle), c = std::cos(angle);
        return {radius * s * s * s, 0, radius * (13*c - 5*std::cos(2*angle) - 2*std::cos(3*angle) - std::cos(4*angle)) / 17};
    } else if (style != 0) {
        const int points = style == 8 ? 4 : style == 9 || style == 11 ? 6 : style == 12 ? 12 : 5;
        const float wave = std::cos(points * angle);
        radius *= style == 12 ? (wave > 0 ? 1.0f : 0.83f) : 0.76f + 0.24f * wave;
    }
    return {radius * std::cos(angle), 0, radius * std::sin(angle)};
}

void rings(Mesh& mesh, const std::vector<Ring>& effects, Settings config, Clock::time_point now, bool damageRing, float time) {
    constexpr int Segments = 96;
    for (const auto& ring : effects) {
        const float age = seconds(now - ring.start);
        const float progress = age / config.effectDuration;
        if (progress < 0 || progress >= 1) continue;
        auto center = feet(ring.box);
        center.y += damageRing ? (ring.box.max.y - ring.box.min.y) * std::abs(std::sin(Pi * age * config.effectSpeed)) : 0.035f;
        const float radius = config.effectSize * (damageRing ? 1.15f : (0.2f + 0.8f * progress));
        const auto color = tint(config, 1 - progress, time);
        for (int i = 0; i < Segments; ++i) {
            mesh.push_back({add(center, shape(i * (2 * Pi / Segments), radius, config.style)), color});
            mesh.push_back({add(center, shape((i + 1) * (2 * Pi / Segments), radius, config.style)), color});
        }
    }
}

void wingsMesh(Mesh& mesh, Box box, Settings config, float yaw, float motion, float time) {
    const float angle = yaw * Pi / 180;
    const Vec3 right{std::cos(angle), 0, std::sin(angle)};
    const Vec3 back{std::sin(angle), 0, -std::cos(angle)};
    auto root = add(feet(box), scale(back, 0.22f));
    root.y += (box.max.y - box.min.y) * 0.73f;
    const float flap = (0.12f + motion * 0.35f) * std::sin(time * 7) + motion * 0.3f;
    constexpr std::array<float, 10> widths{1.35f, 1.20f, 1.25f, 1.0f, 0.85f, 1.4f, 0.75f, 1.55f, 1.1f, 0.85f};
    constexpr std::array<float, 10> tops{.65f, .9f, .55f, .45f, 1.1f, .8f, 1.f, .7f, .5f, .35f};
    const float width = widths[config.style], top = tops[config.style];
    auto main = tint(config, 1, time);
    const sdk::Color shadow{main.r * .52f, main.g * .52f, main.b * .52f, main.a};
    for (float side : {-1.f, 1.f}) {
        const auto point = [&](float x, float y, float z) {
            return add(root, scale(add(add(scale(right, side * x), {0, y, 0}), scale(back, z + flap * x)), config.effectSize));
        };
        const bool feather = config.style == 1 || config.style == 5;
        const Vec3 joint = point(width * .48f, top * .4f, .02f);
        const std::array<Vec3, 5> edge{point(0, .04f, 0), point(width * .44f, top, -.01f),
            point(width, top * .68f, .17f), point(width * (feather ? .78f : .58f), -.18f, .24f), point(width * .23f, -.43f, .12f)};
        for (std::size_t i = 0; i < edge.size(); ++i) {
            // Mode 1 takes quads: repeat the triangle's final corner.
            const auto a = edge[i], b = edge[(i + 1) % edge.size()];
            mesh.insert(mesh.end(), {{joint, main}, {a, main}, {b, shadow}, {b, shadow},
                                     {b, shadow}, {b, shadow}, {a, main}, {joint, main}});
        }
    }
}

void render(void* renderer, void* context) {
    if (!context || (!active(jump) && !active(damage) && !active(wings))) return;
    auto* client = static_cast<sdk::ClientInstance*>(core::gamehooks::clientInstance());
    if (!client || client->levelRenderer() != renderer) return;
    auto* player = client->localPlayer();
    auto* view = client->levelRenderer()->playerRenderer();
    if (!player || !view) return;
    auto* material = core::selectionBoxMaterial(view);
    auto* tess = sdk::field<void*>(context, sdk::offsets::ScreenContext::mTessellator);
    if (!tess || !material) return;
    const auto now = Clock::now();
    const float time = std::fmod(timeAt(now), 3600.0);
    const Vec3 camera = view->cameraPosition();
    Mesh lines, quads;
    {
        std::lock_guard lock(stateMutex);
        if (state.player != player || state.level != player->level() || state.dimension != player->dimension()) return;
        if (active(jump)) rings(lines, state.jumps, jump->settings(), now, false, time);
        if (active(damage)) rings(lines, state.hits, damage->settings(), now, true, time);
        if (active(wings)) {
            const auto box = state.playerSample.update(state.playerBox, timeAt(now));
            if (distanceToBoxSquared(camera, box) > 0.35f) wingsMesh(quads, box, wings->settings(), state.yaw, state.motion, time);
        }
    }
    if (lines.empty() && quads.empty()) return;
    core::ScopedShaderColor tintGuard(context);
    if (!tintGuard) return;
    draw(context, tess, material, camera, lines, 4);
    draw(context, tess, material, camera, quads, 1);
}
}

WorldEffectModule::WorldEffectModule(const char* name, const char* description, Kind kind)
    : Module(name, description), m_kind(kind) {
    hideInHudEditor = true;
    if (kind == Kind::Jump) jump = this;
    else if (kind == Kind::Damage) { damage = this; m_settings.color = 0xFFFF5555; }
    else { wings = this; m_settings.color = 0xFFAA77DD; }
}

void WorldEffectModule::onInit() {
    if (m_kind == Kind::Jump) {
        bettertools::events::bus().subscribe<bettertools::events::LocalPlayerTickEvent>(tick);
        bettertools::core::worldrender::subscribe(bettertools::core::worldrender::Phase::After, render);
    } else if (m_kind == Kind::Damage) {
        bettertools::core::hitfeedback::subscribe(confirmedHit, [] { return active(damage); });
    }
}

void WorldEffectModule::onDisable() {
    std::lock_guard lock(stateMutex);
    if (m_kind == Kind::Jump) { state.jumps.clear(); state.stable = 0; }
    if (m_kind == Kind::Damage) state.hits.clear();
    if (!active(jump) && !active(damage) && !active(wings)) state = {};
}

WorldEffectModule::Settings WorldEffectModule::settings() { std::lock_guard lock(m_mutex); return m_settings; }

void WorldEffectModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    std::lock_guard lock(m_mutex);
    const auto number = [&](const char* key, float& out, float low, float high) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_number()) return;
        const auto value = it->get<float>();
        if (std::isfinite(value)) out = std::clamp(value, low, high);
    };
    number("effectDuration", m_settings.effectDuration, .1f, 10);
    number("effectSize", m_settings.effectSize, .5f, 2.5f);
    number("effectSpeed", m_settings.effectSpeed, .25f, 4);
    number("rainbowSpeed", m_settings.rainbowSpeed, .1f, 5);
    m_settings.rainbow = j.value("rainbow", m_settings.rainbow);
    m_settings.showPlayers = j.value("showPlayers", m_settings.showPlayers);
    m_settings.showMobs = j.value("showMobs", m_settings.showMobs);
    const auto text = j.value("effectColor", std::string{});
    if ((text.size() == 7 || text.size() == 9) && text.front() == '#') {
        try { std::size_t end; const auto value = std::stoul(text.substr(1), &end, 16);
              if (end == text.size() - 1) m_settings.color = value | (text.size() == 7 ? 0xFF000000u : 0u); } catch (...) {}
    }
    const auto raw = j.value(m_kind == Kind::Wings ? "wingStyle" : "effectStyle", std::string{});
    try { m_settings.style = std::clamp(std::stoi(raw), 0, m_kind == Kind::Wings ? 9 : 12); } catch (...) {}
}

void WorldEffectModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    const auto config = settings();
    const bool wing = m_kind == Kind::Wings;
    j[wing ? "wingStyle" : "effectStyle"] = std::to_string(config.style) + (wing ? WingStyles : CircleStyles);
    if (!wing) j["effectDuration"] = config.effectDuration;
    j["effectSize"] = config.effectSize;
    j["rainbow"] = config.rainbow;
    j["rainbowSpeed"] = config.rainbowSpeed;
    char color[12];
    std::snprintf(color, sizeof(color), "#%08X", config.color);
    j["effectColor"] = color;
    if (m_kind == Kind::Damage) {
        j["effectSpeed"] = config.effectSpeed;
        j["showPlayers"] = config.showPlayers;
        j["showMobs"] = config.showMobs;
    }
}
