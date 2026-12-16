#pragma once

#include <string>

namespace bettertools::core::gamehooks {

bool install();
void uninstall();
void* clientInstance();
std::string gameVersion();

}
