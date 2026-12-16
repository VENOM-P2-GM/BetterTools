#include "modules/hud/betterf3_telemetry.hpp"

#include <cassert>

int main() {
    using betterf3::telemetry::parseMemorySnapshot;

    const auto memory = parseMemorySnapshot(
        "MemTotal:       8192000 kB\n"
        "MemFree:        1024000 kB\n"
        "MemAvailable:   4096000 kB\n"
        "Buffers:         100000 kB\n",
        "Name:\tgame\nVmPeak:\t123456 kB\nVmRSS:\t512000 kB\n");
    assert(memory.totalKb == 8192000);
    assert(memory.availableKb == 4096000);
    assert(memory.usedKb() == 4096000);
    assert(memory.processRssKb == 512000);

    const auto fallback = parseMemorySnapshot(
        "MemTotal: 4096 kB\nMemFree: 8192 kB\n",
        "VmRSS: 2048 kB\n");
    assert(fallback.totalKb == 4096);
    assert(fallback.availableKb == 4096);
    assert(fallback.usedKb() == 0);
    assert(fallback.processRssKb == 2048);

    const auto missing = parseMemorySnapshot("", "");
    assert(missing.totalKb == 0);
    assert(missing.availableKb == 0);
    assert(missing.processRssKb == 0);
}
