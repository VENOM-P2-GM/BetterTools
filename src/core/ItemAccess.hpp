#pragma once

namespace bettertools::core {

int itemStackDamage(void* stack);
short itemStackMaxDamage(const void* stack);
unsigned int itemAnimationFrame(void* item, void* player, void* stack);

}
