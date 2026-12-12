#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>
#include <utility>

namespace bettertools::commentkey::packet12670 {
// Derived from one arm64 library reported as 1.26.70. Not a portable SDK
// definition: changing a std::variant without its real C++ type is inherently
// ABI-sensitive, and these numbers are not a substitute for in-game testing.
inline constexpr std::size_t VariantOffset = 0x88;
inline constexpr std::size_t FirstStringOffset = 0x90;
inline constexpr std::size_t SecondStringOffset = 0xa8;
inline constexpr std::size_t DiscriminatorOffset = 0xc8;
inline constexpr std::size_t MinPacketSize = 0xd0;
inline constexpr std::uint32_t MessageOnly = 0;
inline constexpr std::uint32_t AuthorAndMessage = 1;
inline constexpr unsigned char ChatType = 1;

// Only prepare an already constructed MessageOnly packet. The caller must
// guarantee the exact game's ABI and object size; layout checks alone cannot
// prove validity. Construct both potentially throwing input strings BEFORE
// calling this function; their move constructors must not throw. This helper
// is not connected to the runtime or network sender.
template <class String>
bool prepareChat(void* object, std::size_t size, String author, String message) {
    static_assert(sizeof(String) == 24, "Expected 24-byte Android libc++ string ABI");
    static_assert(alignof(String) <= 8, "Unexpected string alignment");
    static_assert(std::is_nothrow_move_constructible_v<String>);
    if (!object || size < MinPacketSize ||
        reinterpret_cast<std::uintptr_t>(object) % alignof(String) != 0) return false;
    auto* bytes = static_cast<unsigned char*>(object);
    std::uint32_t active;
    std::memcpy(&active, bytes + DiscriminatorOffset, sizeof(active));
    if (active != MessageOnly) return false;

    auto* first = std::launder(reinterpret_cast<String*>(bytes + FirstStringOffset));
    std::destroy_at(first);
    std::construct_at(reinterpret_cast<String*>(bytes + FirstStringOffset), std::move(author));
    std::construct_at(reinterpret_cast<String*>(bytes + SecondStringOffset), std::move(message));
    bytes[VariantOffset] = ChatType;
    active = AuthorAndMessage;
    std::memcpy(bytes + DiscriminatorOffset, &active, sizeof(active));
    return true;
}
} // namespace bettertools::commentkey::packet12670
