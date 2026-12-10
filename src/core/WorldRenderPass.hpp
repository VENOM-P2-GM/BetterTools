#pragma once

namespace bettertools::core::worldrender {

enum class Phase { Before, After };
using Callback = void (*)(void* levelRenderer, void* screenContext);

bool subscribe(Phase phase, Callback callback);

}
