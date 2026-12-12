#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// Metadata only, for the one verified AArch64 libc++ build. Never dereference
// the string's data pointer or record string contents, lengths, or identities.
namespace bettertools::commentkey::observation {
enum class Presence { Absent, Empty, Present, Unknown };

inline Presence stringPresence(const unsigned char* string) {
    // Android libc++ 24-byte string representation; this is still only a
    // build-specific hypothesis, not a portable C++ object inspection API.
    if (!(string[0] & 1)) {
        const unsigned size = string[0] >> 1;
        if (size > 22) return Presence::Unknown;
        return size ? Presence::Present : Presence::Empty;
    }
    std::uint64_t size = 0;
    std::memcpy(&size, string + 8, sizeof(size));
    return size ? Presence::Present : Presence::Empty;
}

inline const char* name(Presence p) {
    switch (p) {
        case Presence::Absent: return "absent";
        case Presence::Empty: return "empty";
        case Presence::Present: return "present";
        default: return "unknown";
    }
}

struct Fields {
    unsigned type = 0;
    std::uint32_t variant = 0;
    Presence field38 = Presence::Unknown;
    Presence field50 = Presence::Unknown;
    Presence field68 = Presence::Unknown;
    Presence first = Presence::Unknown;
    Presence second = Presence::Unknown;
};

// Caller must first ensure this is a live TextPacket object from the exact
// build. The vtable comparison is a further filter, not a proof of validity.
inline bool inspect(const void* packet, std::size_t size, std::uintptr_t expectedVtable, Fields& out) {
    if (!packet || !expectedVtable || size < 0xd0) return false;
    auto* bytes = static_cast<const unsigned char*>(packet);
    std::uintptr_t vtable = 0;
    std::memcpy(&vtable, bytes, sizeof(vtable));
    if (vtable != expectedVtable) return false;
    out.type = bytes[0x88];
    std::memcpy(&out.variant, bytes + 0xc8, sizeof(out.variant));
    out.field38 = stringPresence(bytes + 0x38);
    out.field50 = stringPresence(bytes + 0x50);
    // Byte 0x80 is observed as the engagement flag for an optional-like field.
    if (bytes[0x80] == 0) out.field68 = Presence::Absent;
    else if (bytes[0x80] == 1) out.field68 = stringPresence(bytes + 0x68);
    else out.field68 = Presence::Unknown;
    out.first = Presence::Unknown;
    out.second = Presence::Unknown;
    if (out.variant == 0 || out.variant == 1) out.first = stringPresence(bytes + 0x90);
    if (out.variant == 1) out.second = stringPresence(bytes + 0xa8);
    return true;
}
} // namespace bettertools::commentkey::observation
