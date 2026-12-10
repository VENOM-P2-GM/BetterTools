#pragma once

namespace bettertools::core::uirender {

using Callback = void (*)(void*, void*);
bool subscribe(Callback callback);

}
