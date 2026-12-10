#include "inventoryhud.hpp"
#include "core/GameHooks.hpp"
#include "core/HudItemRender.hpp"
#include "core/InventoryAccess.hpp"
#include "core/ItemAccess.hpp"
#include "core/UiRenderPass.hpp"
#include "modules/ModuleRegistry.hpp"

#include <pl/ModMenuConfig.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <algorithm>

namespace {
using namespace bettertools::core::huditem;
using namespace bettertools::sdk::offsets::Inventory;
constexpr int Columns = 9;
constexpr int MainRows = 3;
constexpr char PositionX[] = "hudPosX";
constexpr char PositionY[] = "hudPosY";
constexpr char SlotSize[] = "slotSize";
constexpr char ShowHotbar[] = "showHotbar";
}

InventoryHudModule::InventoryHudModule()
    : Module("Inventory HUD", "Shows your inventory as an on-screen grid with an optional hotbar row.") {}

void InventoryHudModule::onInit() {
    bettertools::core::uirender::subscribe(renderPass);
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
    element.width = config.size * Columns;
    element.height = config.size * (MainRows + config.hotbar);
    pl::modmenu::submitHudEditorElements(moduleId, std::span(&element, 1));
}

void InventoryHudModule::onDisable() {
    pl::modmenu::submitHudEditorElements(moduleId, std::span<const pl::modmenu::HudEditorElement>{});
}

void InventoryHudModule::onMenuRegistered() {
    using namespace pl::modmenu;
    ConfigSchemaBuilder schema;
    schema.defaultCategory("layout").category("layout", "Layout", "Customize the inventory grid");
    ConfigNodeV2 size;
    size.id = size.key = SlotSize;
    size.title = "Slot Size";
    size.category = "layout";
    size.type = ConfigControlTypeV2::SliderFloat;
    size.minValue = "12";
    size.maxValue = "64";
    size.step = "1";
    size.unit = " px";
    schema.node(std::move(size));
    ConfigNodeV2 hotbar;
    hotbar.id = hotbar.key = ShowHotbar;
    hotbar.title = "Show Hotbar";
    hotbar.category = "layout";
    hotbar.type = ConfigControlTypeV2::Toggle;
    schema.node(std::move(hotbar));
    setConfigSchemaJson(moduleId, schema.toJson());
}

void InventoryHudModule::loadConfig(const nlohmann::json& j) {
    Module::loadConfig(j);
    std::lock_guard lock(m_mutex);
    const auto number = [&](const char* key, float current, float min, float max) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_number()) return current;
        const auto value = it->get<float>();
        return std::isfinite(value) ? std::clamp(value, min, max) : current;
    };
    m_settings.x = number(PositionX, m_settings.x, 0, 4000);
    m_settings.y = number(PositionY, m_settings.y, 0, 4000);
    m_settings.size = number(SlotSize, m_settings.size, 12, 64);
    if (const auto it = j.find(ShowHotbar); it != j.end() && it->is_boolean()) {
        m_settings.hotbar = it->get<bool>();
    }
}

void InventoryHudModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);
    const auto config = settings();
    j[PositionX] = config.x;
    j[PositionY] = config.y;
    j[SlotSize] = config.size;
    j[ShowHotbar] = config.hotbar;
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
    const auto ctor = reinterpret_cast<Ctor>(resolve(SignatureId::BaseActorRenderContextCtor));
    const auto drawItem = reinterpret_cast<RenderItem>(resolve(SignatureId::ItemRendererRenderGuiItemNew));
    if (!ctor || !drawItem || !resolve(SignatureId::BaseActorRenderContextDtor)) return;

    auto* player = getLocalPlayer(client);
    const auto stacks = bettertools::core::InventoryAccess::get().slots(static_cast<bettertools::sdk::Player*>(player));
    if (stacks.size() < Columns * (MainRows + 1) * ItemStackSize) return;
    const auto bounds = getFullClippingRectangle(context);
    if (!validRectangle(bounds)) return;
    auto surface = pl::modmenu::getHudSurfaceSize();
    const float width = bounds.x1 - bounds.x0;
    const float height = bounds.y1 - bounds.y0;
    if (!(surface.width > 0 && surface.height > 0)) surface = {width, height};
    const auto config = settings();
    const float stepX = config.size * width / surface.width;
    const float stepY = config.size * height / surface.height;
    const float icon = std::min(stepX, stepY) * 0.8f;
    const float left = bounds.x0 + config.x * width / surface.width;
    const float top = bounds.y0 + config.y * height / surface.height;
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(icon) || icon <= 0) return;

    auto* screen = bettertools::sdk::field<void*>(context, offsets::MinecraftUIRenderContextScreenContext);
    auto* game = getMinecraftGame(client);
    if (!screen || !game) return;
    alignas(16) std::byte actorContext[offsets::BaseActorRenderContextStorageSize]{};
    ctor(actorContext, screen, client, game);
    auto* renderer = bettertools::sdk::field<void*>(actorContext, offsets::BaseActorRenderContextItemRenderer);
    if (renderer) {
        const int rows = MainRows + config.hotbar;
        const auto texture = getTexture(context, ResourceLocation("textures/ui/hotbar_1"));
        if (texture.clientTexture) {
            for (int row = 0; row < rows; ++row) {
                for (int col = 0; col < Columns; ++col) {
                    drawImage(context, texture.getClientTexture(), {left + col * stepX, top + row * stepY}, {stepX, stepY});
                }
            }
            flushImages(context);
        }
        for (int row = 0; row < rows; ++row) {
            for (int col = 0; col < Columns; ++col) {
                // Bedrock stores hotbar slots first; display them below the main inventory.
                const int index = row == MainRows ? col : (row + 1) * Columns + col;
                auto* stack = stacks.data() + index * ItemStackSize;
                if (stack[ItemStackValid] == std::byte{} || stack[ItemStackCount] == std::byte{}) continue;
                auto* item = getStackItem(stack);
                if (!item) continue;
                const auto frame = bettertools::core::itemAnimationFrame(item, player, stack);
                drawItem(renderer, actorContext, stack, frame, false, 0,
                         left + col * stepX + (stepX - icon) / 2,
                         top + row * stepY + (stepY - icon) / 2, 1, 1, icon / 16);
            }
        }
    }
    destroyBaseActorRenderContext(actorContext);
    if (renderer) flushImages(context);
}
