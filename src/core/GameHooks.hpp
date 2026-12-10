#pragma once

#include <string>

namespace bettertools::core::gamehooks {

bool install();
void uninstall();
void* clientInstance();

// Version string reported by the game's version API. Empty until the game has
// queried it. Modules log it alongside version-specific packet layouts.
const std::string& gameVersion();

}
