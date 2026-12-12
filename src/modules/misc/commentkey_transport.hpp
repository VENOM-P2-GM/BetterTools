#pragma once
#include <functional>
#include <string>

namespace bettertools::commentkey {
// Returns an empty callback unless the loaded library is the validated build.
// The returned callback must only be invoked on the game's client-update thread.
std::function<void(const std::string&)> makeGameSender();
// Diagnostic observation is gated by module state and never records content.
void setObservationEnabled(bool enabled);
void shutdownObservation();
}
