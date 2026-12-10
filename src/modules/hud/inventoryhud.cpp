#include "inventoryhud.hpp"
#include "core/GameHooks.hpp"
#include "core/HudItemRender.hpp"
#include "core/InventoryAccess.hpp"
#include "core/ItemAccess.hpp"
#include "core/UiRenderPass.hpp"
#include "modules/ModuleRegistry.hpp"

#include <pl/ModMenuConfig.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/events/EventBus.hpp>
#include <charconv>
#include <algorithm>

namespace {
using namespace bettertools::core::huditem;
using namespace bettertools::sdk::offsets::Inventory;
constexpr char PositionX[] = "hudPosX";
constexpr char PositionY[] = "hudPosY";

std::uint32_t color(std::string_view text, std::uint32_t fallback) {
    if (text.starts_with('#')) text.remove_prefix(1);
    if (text.size() != 6 && text.size() != 8) return fallback;
    std::uint32_t value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value, 16);
    if (error != std::errc{} || end != text.data() + text.size()) return fallback;
    return text.size() == 6 ? 0xFF000000u | value : value;
}
}

int InventoryHudModule::Settings::rows() const {
    return (MainSlots + columns - 1) / columns +
        (hotbar ? (HotbarSlots + columns - 1) / columns : 0);
}

std::pair<float, float> InventoryHudModule::Settings::position(int cell) const {
    int rowOffset = 0;
    if (cell >= MainSlots) {
        cell -= MainSlots;
        rowOffset = (MainSlots + columns - 1) / columns;
    }
    return {x + (cell % columns) * (size + gap), y + (rowOffset + cell / columns) * (size + gap)};
}

InventoryHudModule::InventoryHudModule()
    : Module("Inventory HUD", "Shows your inventory as an on-screen grid with an optional hotbar row.") {}

void InventoryHudModule::onInit() {
    bettertools::core::uirender::subscribe(renderPass);
    using namespace bettertools::events;
    bus().subscribe<ScreenStateEvent>([this](const auto& event) {
        if (event.screen != ScreenKind::Container) return;
        if (event.phase == ScreenPhase::Opened) {
            ++m_containerDepth;
        } else {
            int depth = m_containerDepth.load();
            while (depth > 0 && !m_containerDepth.compare_exchange_weak(depth, depth - 1)) {}
        }
    });
}

InventoryHudModule::Settings InventoryHudModule::settings() {
    std::lock_guard lock(m_mutex);
    return m_settings;
}

void InventoryHudModule::onFrame() {
    if (!enabled) return;
    const auto config = settings();
    pl::modmenu::HudEditorElement element{};
    element.elementId = "bettertools.inventoryhud.grid";
    element.displayName = name;
    element.positionKeyX = PositionX;
    element.positionKeyY = PositionY;
    element.x = config.x;
    element.y = config.y;
    element.width = config.columns * (config.size + config.gap) - config.gap;
    element.height = config.rows() * (config.size + config.gap) - config.gap;
    element.gridSize = config.gridSize;
    element.gridGap = config.gridGap;
    element.snapThreshold = config.snapDistance;
    element.snapFlags =
        (config.snapGrid ? pl::modmenu::HudSnapGrid : pl::modmenu::HudSnapNone) |
        (config.snapElements ? pl::modmenu::HudSnapElements : pl::modmenu::HudSnapNone) |
        (config.snapCenter ? pl::modmenu::HudSnapScreenCenter : pl::modmenu::HudSnapNone);
    pl::modmenu::submitHudEditorElements(moduleId, std::span(&element, 1));

    std::vector<pl::modmenu::DrawCommand> commands;
    if (!(config.hideInContainer && m_containerDepth.load())) {
        std::array<Slot, MaxSlots> slots;
        {
            std::lock_guard lock(m_mutex);
            slots = m_slots;
        }
        const auto countTint = color(config.countColor, 0xFFFFFFFFu);
        for (int i = 0; i < (config.hotbar ? MaxSlots : MainSlots); ++i) {
            const auto [x, y] = config.position(i);
            const auto& slot = slots[i];
            if (config.durability && slot.damage > 0 && slot.maxDamage > 0) {
                const float remaining = 1.0f - std::clamp(float(slot.damage) / slot.maxDamage, 0.0f, 1.0f);
                pl::modmenu::DrawCommand bar{};
                bar.type = pl::modmenu::DrawCommandType::RectFilled;
                bar.x = x + config.size * 0.15f;
                bar.y = y + config.size * 0.82f;
                bar.w = config.size * 0.7f;
                bar.h = config.size * 0.10f;
                bar.color = 0xFF000000u;
                commands.push_back(bar);
                bar.w *= remaining;
                bar.h *= 0.5f;
                const auto red = static_cast<std::uint32_t>((1 - remaining) * 255);
                bar.color = 0xFF000000u | (red << 16) | ((255 - red) << 8);
                if (bar.w > 0) commands.push_back(bar);
            }
            if (config.count && slot.count > 1) {
                pl::modmenu::DrawCommand text{};
                text.type = pl::modmenu::DrawCommandType::Text;
                text.x = x + config.size * 0.95f;
                text.y = y + config.size * 0.96f;
                text.w = -1.0f;
                text.size = std::min(config.countSize, config.size * 0.45f);
                text.color = countTint;
                text.text = std::to_string(slot.count);
                commands.push_back(std::move(text));
            }
        }
    }
    pl::modmenu::submitDrawCommands(moduleId, commands);
}

void InventoryHudModule::clearSlots() {
    std::lock_guard lock(m_mutex);
    m_slots = {};
}

void InventoryHudModule::onDisable() {
    clearSlots();
    pl::modmenu::submitDrawCommands(moduleId, std::span<const pl::modmenu::DrawCommand>{});
    pl::modmenu::submitHudEditorElements(moduleId, std::span<const pl::modmenu::HudEditorElement>{});
}

void InventoryHudModule::onMenuRegistered() {
    using namespace pl::modmenu;
    using Type = ConfigControlTypeV2;
    ConfigSchemaBuilder schema;
    schema.defaultCategory("grid")
        .category("grid", "Grid", "Inventory layout")
        .category("details", "Slot Details", "Counts, durability and backgrounds")
        .category("visibility", "Visibility", "When to show the inventory")
        .category("editor", "HUD Editor", "Snapping and placement");
    const auto add = [&](const char* key, const char* title, const char* category,
                         Type type = Type::Toggle, const char* min = "", const char* max = "",
                         const char* step = "", const char* dependency = nullptr) {
        ConfigNodeV2 node{};
        node.id = node.key = key;
        node.title = title;
        node.category = category;
        node.type = type;
        node.minValue = min;
        node.maxValue = max;
        node.step = step;
        if (dependency) node.visibleWhen = {{dependency, ConfigConditionOpV2::Truthy, {}}};
        schema.node(std::move(node));
    };
    add("keybind", "Toggle Keybind", "grid", Type::Keybind);
    add("m_columns", "Columns", "grid", Type::SliderInt, "1", "27", "1");
    add("m_slotSize", "Slot Size", "grid", Type::SliderFloat, "8", "100", "1");
    add("m_slotGap", "Slot Gap", "grid", Type::SliderFloat, "0", "50", "1");
    add("showHotbar", "Show Hotbar", "grid");
    add("m_showStackCount", "Stack Count", "details");
    add("m_showDurability", "Durability Bar", "details");
    add("m_countTextSize", "Count Text Size", "details", Type::SliderFloat, "6", "40", "1", "m_showStackCount");
    add("m_countColor", "Count Text Color", "details", Type::Color, "", "", "", "m_showStackCount");
    add("m_slotBackground", "Slot Background", "details");
    add("m_slotBgOpacity", "Background Opacity", "details", Type::SliderFloat, "0.05", "1", "0.05", "m_slotBackground");
    add("m_slotBgColor", "Background Color", "details", Type::Color, "", "", "", "m_slotBackground");
    add("m_hideInContainer", "Hide While Inventory Is Open", "visibility");
    add("m_gridSize", "Snap Grid Size", "editor", Type::SliderFloat, "1", "100", "1", "m_snapToGrid");
    add("m_gridGap", "Snap Grid Gap", "editor", Type::SliderFloat, "0", "100", "1", "m_snapToGrid");
    add("m_snapThreshold", "Snap Distance", "editor", Type::SliderFloat, "1", "100", "1");
    add("m_snapToGrid", "Snap to Grid", "editor");
    add("m_snapToElements", "Snap to Elements", "editor");
    add("m_snapToScreenCenter", "Snap to Screen Center", "editor");
    setConfigSchemaJson(moduleId, schema.toJson());
}

void InventoryHudModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    std::lock_guard lock(m_mutex);
    const auto number = [&](const char* key, auto& target, float min, float max) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_number()) return;
        const float value = it->get<float>();
        if (std::isfinite(value)) target = std::clamp(value, min, max);
    };
    const auto read = [&](const char* key, auto& target) {
        const auto it = j.find(key);
        if (it != j.end() && it->type() == nlohmann::json(target).type()) it->get_to(target);
    };
    number(PositionX, m_settings.x, 0, 4000);
    number(PositionY, m_settings.y, 0, 4000);
    // Accept the earlier size key when loading an existing configuration.
    number("slotSize", m_settings.size, 8, 100);
    number("m_columns", m_settings.columns, 1, 27);
    number("m_slotSize", m_settings.size, 8, 100);
    number("m_slotGap", m_settings.gap, 0, 50);
    read("showHotbar", m_settings.hotbar);
    read("m_showStackCount", m_settings.count);
    read("m_showDurability", m_settings.durability);
    number("m_countTextSize", m_settings.countSize, 6, 40);
    read("m_countColor", m_settings.countColor);
    read("m_slotBackground", m_settings.background);
    number("m_slotBgOpacity", m_settings.opacity, 0.05, 1);
    read("m_slotBgColor", m_settings.backgroundColor);
    read("m_hideInContainer", m_settings.hideInContainer);
    number("m_gridSize", m_settings.gridSize, 1, 100);
    number("m_gridGap", m_settings.gridGap, 0, 100);
    number("m_snapThreshold", m_settings.snapDistance, 1, 100);
    read("m_snapToGrid", m_settings.snapGrid);
    read("m_snapToElements", m_settings.snapElements);
    read("m_snapToScreenCenter", m_settings.snapCenter);
}

void InventoryHudModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    const auto config = settings();
    j[PositionX] = config.x;
    j[PositionY] = config.y;
    j["m_columns"] = config.columns;
    j["m_slotSize"] = config.size;
    j["m_slotGap"] = config.gap;
    j["showHotbar"] = config.hotbar;
    j["m_showStackCount"] = config.count;
    j["m_showDurability"] = config.durability;
    j["m_countTextSize"] = config.countSize;
    j["m_countColor"] = config.countColor;
    j["m_slotBackground"] = config.background;
    j["m_slotBgOpacity"] = config.opacity;
    j["m_slotBgColor"] = config.backgroundColor;
    j["m_hideInContainer"] = config.hideInContainer;
    j["m_gridSize"] = config.gridSize;
    j["m_gridGap"] = config.gridGap;
    j["m_snapThreshold"] = config.snapDistance;
    j["m_snapToGrid"] = config.snapGrid;
    j["m_snapToElements"] = config.snapElements;
    j["m_snapToScreenCenter"] = config.snapCenter;
}

void InventoryHudModule::renderPass(void* context, void*) {
    auto* module = static_cast<InventoryHudModule*>(ModuleRegistry::get().find("bettertools.Inventory HUD"));
    if (!module || !module->enabled || !context) return;
    auto* client = bettertools::sdk::field<void*>(context,
        bettertools::sdk::offsets::MinecraftUIRenderContext::mClient);
    if (client && client == bettertools::core::gamehooks::clientInstance()) module->render(context, client);
}

void InventoryHudModule::render(void* context, void* client) {
    using bettertools::memory::resolve;
    using bettertools::memory::SignatureId;
    namespace offsets = bettertools::sdk::offsets::ShulkerPreview;
    using Ctor = void (*)(void*, void*, void*, void*);
    using RenderItem = void (*)(void*, void*, void*, unsigned int, bool, unsigned int,
                                float, float, float, float, float);
    using Fill = void (*)(void*, const RectangleArea&, const Color&, float);
    const auto config = settings();
    if (config.hideInContainer && m_containerDepth.load()) {
        clearSlots();
        return;
    }
    const auto ctor = reinterpret_cast<Ctor>(resolve(SignatureId::BaseActorRenderContextCtor));
    const auto drawItem = reinterpret_cast<RenderItem>(resolve(SignatureId::ItemRendererRenderGuiItemNew));
    auto* player = getLocalPlayer(client);
    const auto stacks = bettertools::core::InventoryAccess::get().slots(static_cast<bettertools::sdk::Player*>(player));
    const auto bounds = getFullClippingRectangle(context);
    auto* screen = bettertools::sdk::field<void*>(context, offsets::MinecraftUIRenderContextScreenContext);
    auto* game = getMinecraftGame(client);
    if (!ctor || !drawItem || !resolve(SignatureId::BaseActorRenderContextDtor) || !screen || !game ||
        stacks.size() < MaxSlots * ItemStackSize || !validRectangle(bounds)) {
        clearSlots();
        return;
    }

    auto surface = pl::modmenu::getHudSurfaceSize();
    const float width = bounds.x1 - bounds.x0;
    const float height = bounds.y1 - bounds.y0;
    if (!(surface.width > 0 && surface.height > 0)) surface = {width, height};
    const float sx = width / surface.width, sy = height / surface.height;
    const float cellWidth = config.size * sx, cellHeight = config.size * sy;
    const float icon = std::min(cellWidth, cellHeight) * 0.8f;

    alignas(16) std::byte actorContext[offsets::BaseActorRenderContextStorageSize]{};
    ctor(actorContext, screen, client, game);
    auto* renderer = bettertools::sdk::field<void*>(actorContext, offsets::BaseActorRenderContextItemRenderer);
    std::array<Slot, MaxSlots> slots{};
    if (renderer) {
        const int count = config.hotbar ? MaxSlots : MainSlots;
        const auto fill = reinterpret_cast<Fill>(resolve(SignatureId::MinecraftUIRenderContextFillRectangle));
        if (config.background && fill) {
            const auto rgb = color(config.backgroundColor, 0xFF000000u);
            const Color tint{((rgb >> 16) & 255) / 255.0f, ((rgb >> 8) & 255) / 255.0f,
                             (rgb & 255) / 255.0f, 1.0f};
            for (int i = 0; i < count; ++i) {
                const auto [x, y] = config.position(i);
                const float left = bounds.x0 + x * sx, top = bounds.y0 + y * sy;
                fill(context, {left, left + cellWidth, top, top + cellHeight}, tint, config.opacity);
            }
            flushImages(context);
        }
        for (int i = 0; i < count; ++i) {
            const int index = i < MainSlots ? i + HotbarSlots : i - MainSlots;
            auto* stack = stacks.data() + index * ItemStackSize;
            if (stack[ItemStackValid] == std::byte{} || stack[ItemStackCount] == std::byte{}) continue;
            auto* item = getStackItem(stack);
            if (!item) continue;
            slots[i].count = std::to_integer<int>(stack[ItemStackCount]);
            if (config.durability) {
                slots[i].maxDamage = bettertools::core::itemStackMaxDamage(stack);
                if (slots[i].maxDamage > 0) slots[i].damage = bettertools::core::itemStackDamage(stack);
            }
            const auto [x, y] = config.position(i);
            const auto frame = bettertools::core::itemAnimationFrame(item, player, stack);
            drawItem(renderer, actorContext, stack, frame, false, 0,
                     bounds.x0 + x * sx + (cellWidth - icon) / 2,
                     bounds.y0 + y * sy + (cellHeight - icon) / 2, 1, 1, icon / 16);
        }
    }
    destroyBaseActorRenderContext(actorContext);
    if (renderer) flushImages(context);
    {
        std::lock_guard lock(m_mutex);
        m_slots = slots;
    }
}
