#include "betterf3_telemetry.hpp"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <fstream>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/utsname.h>
#include <unistd.h>

#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

namespace betterf3::telemetry {
namespace {

std::string_view trim(std::string_view value) noexcept {
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.front()))) value.remove_prefix(1);
    while (!value.empty() && std::isspace(static_cast<unsigned char>(value.back()))) value.remove_suffix(1);
    return value;
}

std::uint64_t parseUnsigned(std::string_view value) noexcept {
    value = trim(value);
    std::uint64_t parsed = 0;
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), parsed);
    return error == std::errc{} && end == value.data() + value.size() ? parsed : 0;
}

std::string property(const char* name) {
#if defined(__ANDROID__)
    char value[PROP_VALUE_MAX]{};
    if (__system_property_get(name, value) > 0) return value;
#else
    (void)name;
#endif
    return {};
}

struct HostInfo {
    std::string os;
    std::string cpuModel;
    int cpuCores = 0;
};

std::string readCpuModel() {
    std::ifstream input("/proc/cpuinfo");
    std::string line;
    std::string hardware;
    std::string modelName;
    std::string processor;
    while (std::getline(input, line)) {
        const auto colon = line.find(':');
        if (colon == std::string::npos) continue;
        const auto key = trim(std::string_view(line).substr(0, colon));
        const auto value = trim(std::string_view(line).substr(colon + 1));
        if (key == "Hardware" && hardware.empty()) hardware.assign(value);
        else if ((key == "model name" || key == "Model") && modelName.empty()) modelName.assign(value);
        else if (key == "Processor" && processor.empty()) processor.assign(value);
    }

    // Android exposes the SoC marketing name more reliably than cpuinfo on
    // many ARM devices; prefer it only when it is available.
    auto soc = property("ro.soc.model");
    if (soc.empty()) soc = property("ro.board.platform");
    if (!soc.empty()) return soc;
    if (!modelName.empty()) return modelName;
    if (!hardware.empty()) return hardware;
    return processor;
}

HostInfo readHostInfo() {
    HostInfo result;
    struct utsname info{};
    if (uname(&info) == 0) {
#if defined(__ANDROID__)
        const auto release = property("ro.build.version.release");
        result.os = release.empty() ? "Android" : "Android " + release;
#else
        result.os = info.sysname;
        if (info.release[0] != '\0') result.os += " " + std::string(info.release);
#endif
        if (info.machine[0] != '\0') result.os += " (" + std::string(info.machine) + ")";
    }
    if (result.os.empty()) result.os = "Unknown OS";
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    if (cores > 0 && cores <= 1024) result.cpuCores = static_cast<int>(cores);
    result.cpuModel = readCpuModel();
    if (result.cpuModel.size() > 72) result.cpuModel.resize(72);
    return result;
}

std::string readTextFile(const char* path) {
    std::ifstream input(path);
    if (!input) return {};
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

} // namespace

MemorySnapshot parseMemorySnapshot(std::string_view meminfo, std::string_view processStatus) {
    MemorySnapshot result;
    while (!meminfo.empty()) {
        const auto newline = meminfo.find('\n');
        auto line = meminfo.substr(0, newline);
        meminfo = newline == std::string_view::npos ? std::string_view{} : meminfo.substr(newline + 1);
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        const auto key = trim(line.substr(0, colon));
        auto value = trim(line.substr(colon + 1));
        const auto space = value.find_first_of(" \t");
        if (space != std::string_view::npos) value = value.substr(0, space);
        if (key == "MemTotal") result.totalKb = parseUnsigned(value);
        else if (key == "MemAvailable") result.availableKb = parseUnsigned(value);
        else if (key == "MemFree" && result.availableKb == 0) result.availableKb = parseUnsigned(value);
    }

    while (!processStatus.empty()) {
        const auto newline = processStatus.find('\n');
        auto line = processStatus.substr(0, newline);
        processStatus = newline == std::string_view::npos ? std::string_view{} : processStatus.substr(newline + 1);
        if (!line.starts_with("VmRSS:")) continue;
        auto value = trim(line.substr(6));
        const auto space = value.find_first_of(" \t");
        if (space != std::string_view::npos) value = value.substr(0, space);
        result.processRssKb = parseUnsigned(value);
        break;
    }

    result.availableKb = std::min(result.availableKb, result.totalKb);
    return result;
}

SystemSnapshot collectSystemSnapshot() {
    static std::once_flag hostOnce;
    static HostInfo host;
    std::call_once(hostOnce, [] { host = readHostInfo(); });

    SystemSnapshot result;
    result.os = host.os;
    result.cpuModel = host.cpuModel;
    result.cpuCores = host.cpuCores;
    result.memory = parseMemorySnapshot(readTextFile("/proc/meminfo"),
                                        readTextFile("/proc/self/status"));
    return result;
}

} // namespace betterf3::telemetry
