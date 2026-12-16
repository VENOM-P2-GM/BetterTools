#pragma once

#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/SafeRead.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>

namespace bettertools::sdk {
namespace detail {

inline constexpr std::size_t MaxBlockNameLength = 512;

static_assert(std::is_trivially_copyable_v<std::string_view>);

inline bool copyReadableName(const char* data, std::size_t length, std::string& output) {
    if (length > MaxBlockNameLength || (length != 0 && !data)) return false;
    std::array<char, MaxBlockNameLength> buffer{};
    if (length != 0 && !safeReadMemory(data, buffer.data(), length)) return false;
    output.assign(buffer.data(), length);
    return true;
}

#if defined(_LIBCPP_VERSION)
inline bool copyLibCppString(const void* source, std::string& output) {
    if constexpr (sizeof(std::string) != 24 || sizeof(void*) != 8 ||
                  std::endian::native != std::endian::little) {
        return false;
    } else {
        std::array<std::byte, 24> raw{};
        if (!safeReadMemory(source, raw.data(), raw.size())) return false;

#if defined(_LIBCPP_ABI_ALTERNATE_STRING_LAYOUT)
        const auto tag = std::to_integer<std::uint8_t>(raw[23]);
        if ((tag & 0x80u) == 0) {
            const std::size_t length = tag & 0x7Fu;
            if (length >= 23) return false;
            output.assign(reinterpret_cast<const char*>(raw.data()), length);
            return true;
        }

        std::uintptr_t dataAddress = 0;
        std::size_t length = 0;
        std::uintptr_t encodedCapacity = 0;
        std::memcpy(&dataAddress, raw.data(), sizeof(dataAddress));
        std::memcpy(&length, raw.data() + 8, sizeof(length));
        std::memcpy(&encodedCapacity, raw.data() + 16, sizeof(encodedCapacity));
        constexpr auto longMask = std::uintptr_t{1} << (sizeof(std::uintptr_t) * 8 - 1);
        const auto capacity = encodedCapacity & ~longMask;
#else
        const auto tag = std::to_integer<std::uint8_t>(raw[0]);
        if ((tag & 1u) == 0) {
            const std::size_t length = tag >> 1;
            if (length >= 23) return false;
            output.assign(reinterpret_cast<const char*>(raw.data() + 1), length);
            return true;
        }

        std::uintptr_t encodedCapacity = 0;
        std::size_t length = 0;
        std::uintptr_t dataAddress = 0;
        std::memcpy(&encodedCapacity, raw.data(), sizeof(encodedCapacity));
        std::memcpy(&length, raw.data() + 8, sizeof(length));
        std::memcpy(&dataAddress, raw.data() + 16, sizeof(dataAddress));
        const auto capacity = encodedCapacity & ~std::uintptr_t{1};
#endif
        if (length > MaxBlockNameLength || length >= capacity || (length != 0 && dataAddress == 0)) {
            return false;
        }
        return copyReadableName(reinterpret_cast<const char*>(dataAddress), length, output);
    }
}
#elif defined(__GLIBCXX__) && defined(_GLIBCXX_USE_CXX11_ABI) && _GLIBCXX_USE_CXX11_ABI
inline bool copyLibStdCppString(const void* source, std::string& output) {
    if constexpr (sizeof(std::string) != 32 || sizeof(void*) != 8) {
        return false;
    } else {
        std::array<std::byte, 32> raw{};
        if (!safeReadMemory(source, raw.data(), raw.size())) return false;

        std::uintptr_t dataAddress = 0;
        std::size_t length = 0;
        std::memcpy(&dataAddress, raw.data(), sizeof(dataAddress));
        std::memcpy(&length, raw.data() + 8, sizeof(length));
        if (length > MaxBlockNameLength) return false;

        std::uintptr_t shortDataAddress = 0;
        if (!checkedAddress(source, 16, shortDataAddress)) return false;
        if (dataAddress == shortDataAddress) {
            if (length > 15) return false;
            output.assign(reinterpret_cast<const char*>(raw.data() + 16), length);
            return true;
        }

        std::size_t capacity = 0;
        std::memcpy(&capacity, raw.data() + 16, sizeof(capacity));
        if (length > capacity || (length != 0 && dataAddress == 0)) return false;
        return copyReadableName(reinterpret_cast<const char*>(dataAddress), length, output);
    }
}
#endif

inline bool copyHashedName(const void* object, std::uint32_t kind, std::string& output) {
    std::uintptr_t stringAddress = 0;
    if (!checkedAddress(object, offsets::HashedString::mString, stringAddress)) return false;

    if (kind == 1) {
        std::string_view view;
        if (!safeReadMemory(reinterpret_cast<const void*>(stringAddress), &view, sizeof(view))) return false;
        return copyReadableName(view.data(), view.size(), output);
    }

    if (kind != 0) return false;
#if defined(_LIBCPP_VERSION)
    return copyLibCppString(reinterpret_cast<const void*>(stringAddress), output);
#elif defined(__GLIBCXX__) && defined(_GLIBCXX_USE_CXX11_ABI) && _GLIBCXX_USE_CXX11_ABI
    return copyLibStdCppString(reinterpret_cast<const void*>(stringAddress), output);
#else
    return false;
#endif
}

} // namespace detail

struct ThinFenceConnections {
    bool north = false;
    bool east = false;
    bool south = false;
    bool west = false;
};

class Block {
public:
    std::uint8_t lightEmission() const {
        std::uintptr_t address = 0;
        std::uint8_t value = 0;
        if (!checkedAddress(this, offsets::Block::mLightEmission, address)) return value;
        safeReadValue(reinterpret_cast<const void*>(address), value);
        return value;
    }

    void* blockType() const {
        std::uintptr_t address = 0;
        void* value = nullptr;
        if (!checkedAddress(this, offsets::Block::mBlockType, address)) return nullptr;
        return safeReadValue(reinterpret_cast<const void*>(address), value) ? value : nullptr;
    }

    std::optional<ThinFenceConnections> thinFenceConnections() const {
        using Function = std::uint32_t (*)(const Block*);
        const auto address = memory::resolve(memory::SignatureId::BlockThinFenceConnectionsCall);
        const auto function = reinterpret_cast<Function>(followArm64Call(address));
        if (!function) return std::nullopt;
        const auto value = function(this);
        return ThinFenceConnections{(value & 1u) != 0, (value & 0x100u) != 0,
                                    (value & 0x10000u) != 0, (value & 0x1000000u) != 0};
    }

    // Like fullName(), this view is backed by a per-thread copy and is invalidated
    // by the next fullName() call on the same thread.
    std::string_view fullNameView() const {
        const auto* name = fullName();
        return name ? std::string_view(*name) : std::string_view{};
    }

    // Returns a per-thread copy. Source objects and their backing buffers are
    // read through the kernel, and the returned string remains valid until the
    // next fullName() call on this thread.
    const std::string* fullName() const {
        const auto* name = hashedName();
        if (!name) return nullptr;

        std::uintptr_t kindAddress = 0;
        if (!checkedAddress(name, offsets::HashedString::mStringKind, kindAddress)) return nullptr;
        std::uint32_t kind = 0;
        if (!safeReadValue(reinterpret_cast<const void*>(kindAddress), kind)) return nullptr;

        thread_local std::string value;
        value.clear();
        if (!detail::copyHashedName(name, kind, value) || value.empty()) return nullptr;
        return &value;
    }

private:
    const std::byte* hashedName() const {
        const auto* type = static_cast<const std::byte*>(blockType());
        if (!type) return nullptr;
        std::uintptr_t address = 0;
        constexpr std::size_t nameOffset = offsets::BlockType::mNameInfo + offsets::NameInfo::mFullName;
        if (!checkedAddress(type, nameOffset, address)) return nullptr;
        return reinterpret_cast<const std::byte*>(address);
    }
};

} // namespace bettertools::sdk
