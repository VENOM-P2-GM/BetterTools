#pragma once

#include <cstddef>
#include <span>
#include <string_view>

namespace bettertools::sdk { class Player; }

namespace bettertools::core {

class InventoryAccess {
public:
    static InventoryAccess& get();
    void initialize();
    // Borrowed stack storage, valid only while the game inventory remains unchanged.
    std::span<std::byte> slots(const sdk::Player* player) const;
    int countItems(const sdk::Player* player, std::string_view identifierPart) const;
    int countStack(const void* stack, std::string_view identifierPart) const;

private:
    using GetOffhandSlotFn = const void* (*)(const void*);
    GetOffhandSlotFn m_getOffhandSlot = nullptr;
};

}
