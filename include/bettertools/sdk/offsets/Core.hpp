#pragma once

#include <cstddef>

namespace bettertools::sdk::offsets {

namespace ClientInstance {
inline constexpr std::size_t mGuiData = 0x658;
inline constexpr std::size_t mLevelRenderer = 0x1D0;
}

namespace VTable {
// Verified virtual slots used by the visual render hooks.
inline constexpr std::size_t RenderMaterialGroup_getMaterial = 2;
inline constexpr std::size_t HudPlayerRendererRender = 17;
}

}
