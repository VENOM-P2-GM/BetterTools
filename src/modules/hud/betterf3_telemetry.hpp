#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace betterf3::telemetry {

struct MemorySnapshot {
    std::uint64_t totalKb = 0;
    std::uint64_t availableKb = 0;
    std::uint64_t processRssKb = 0;

    std::uint64_t usedKb() const noexcept {
        return totalKb > availableKb ? totalKb - availableKb : 0;
    }
};

struct SystemSnapshot {
    std::string os;
    std::string cpuModel;
    int cpuCores = 0;
    MemorySnapshot memory;
};

struct RendererSnapshot {
    std::string vendor;
    std::string renderer;
    std::string version;
    int displayWidth = 0;
    int displayHeight = 0;
};

// Parses /proc/meminfo and /proc/self/status text. Keeping this independent
// from file I/O makes the memory calculations straightforward to unit-test.
MemorySnapshot parseMemorySnapshot(std::string_view meminfo, std::string_view processStatus);

// Reads inexpensive Android/Linux system counters. Callers should throttle this
// to roughly once per second so the HUD never puts /proc I/O on every frame.
SystemSnapshot collectSystemSnapshot();

} // namespace betterf3::telemetry
