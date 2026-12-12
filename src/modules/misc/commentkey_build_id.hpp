#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace bettertools::commentkey {
inline constexpr std::array<unsigned char, 20> SupportedBuildId = {
    0xc4, 0x9c, 0xfa, 0x3e, 0x05, 0x86, 0x91, 0x04, 0xc8, 0x91,
    0x54, 0x06, 0xb8, 0x86, 0x59, 0x45, 0xb9, 0xd9, 0xc8, 0xa7
};

// Parse ELF PT_NOTE contents without assuming the buffer's alignment.
inline bool hasSupportedBuildId(const unsigned char* data, std::size_t size) {
    if (!data) return false;
    std::size_t at = 0;
    while (size - at >= 12) {
        std::uint32_t nameSize, descSize, type;
        std::memcpy(&nameSize, data + at, 4);
        std::memcpy(&descSize, data + at + 4, 4);
        std::memcpy(&type, data + at + 8, 4);
        at += 12;
        const auto padded = [](std::uint32_t n) -> std::size_t {
            return (static_cast<std::size_t>(n) + 3) & ~std::size_t(3);
        };
        const std::size_t nameBytes = padded(nameSize);
        const std::size_t descBytes = padded(descSize);
        if (nameBytes > size - at) return false;
        const auto* name = data + at;
        at += nameBytes;
        if (descBytes > size - at) return false;
        const auto* desc = data + at;
        at += descBytes;
        if (type == 3 && nameSize == 4 && std::memcmp(name, "GNU\0", 4) == 0 &&
            descSize == SupportedBuildId.size() &&
            std::memcmp(desc, SupportedBuildId.data(), SupportedBuildId.size()) == 0)
            return true;
    }
    return false;
}
} // namespace bettertools::commentkey
