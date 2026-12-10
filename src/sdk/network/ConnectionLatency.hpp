#pragma once

namespace bettertools::sdk::connectionLatency {

void initialize();
void setSampling(bool enabled);
int currentPing();

}
