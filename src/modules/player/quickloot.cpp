#include "quickloot.hpp"

#include <bettertools/events/EventBus.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <limits>

QuickLootModule::QuickLootModule()
    : Module("Quick Loot", "Moves tapped item stacks from a container into your inventory.") {}

void QuickLootModule::onInit() {
    m_handleAutoPlace = reinterpret_cast<HandleAutoPlaceFn>(
        bettertools::memory::resolve(bettertools::memory::SignatureId::ContainerScreenControllerHandleAutoPlace)
    );

    bettertools::events::bus().subscribe<bettertools::events::ContainerSlotSelectedEvent>(
        [this](auto& event) {
            if (event.afterSelection || !enabled || !m_handleAutoPlace || m_transferring || !event.controller ||
                event.index < 0 || event.collectionName != "container_items") return;
            m_transferring = true;
            struct TransferGuard {
                bool& active;
                ~TransferGuard() { active = false; }
            } guard{m_transferring};
            m_handleAutoPlace(event.controller, std::numeric_limits<int>::max(), event.collectionName, event.index);
            event.cancel();
        },
        bettertools::events::EventPriority::First
    );
}
