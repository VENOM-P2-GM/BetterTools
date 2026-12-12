#include "modules/misc/commentkey_observer.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
using namespace bettertools::commentkey::observation;

int main() {
    std::array<unsigned char, 0xd8> packet{};
    std::uintptr_t vtable = 0x12345678;
    std::memcpy(packet.data(), &vtable, sizeof(vtable));
    std::uint32_t variant = 1;
    std::memcpy(packet.data() + 0xc8, &variant, sizeof(variant));
    packet[0x88] = 1;
    packet[0x38] = 4; // nonempty short string; the content must not be read
    packet[0x50] = 1; // long string
    std::uint64_t longSize = 100;
    std::memcpy(packet.data() + 0x58, &longSize, sizeof(longSize));
    packet[0x80] = 1;
    packet[0x68] = 0; // engaged, empty
    packet[0x90] = 0;
    packet[0xa8] = 2;
    Fields f;
    assert(!inspect(nullptr, packet.size(), vtable, f));
    assert(!inspect(packet.data(), 0xcf, vtable, f));
    assert(!inspect(packet.data(), packet.size(), vtable + 1, f));
    assert(inspect(packet.data(), packet.size(), vtable, f));
    assert(f.type == 1 && f.variant == 1);
    assert(f.field38 == Presence::Present && f.field50 == Presence::Present);
    assert(f.field68 == Presence::Empty && f.first == Presence::Empty && f.second == Presence::Present);
    packet[0x80] = 0;
    assert(inspect(packet.data(), packet.size(), vtable, f));
    assert(f.field68 == Presence::Absent);
    packet[0x80] = 2;
    variant = 99;
    std::memcpy(packet.data() + 0xc8, &variant, sizeof(variant));
    assert(inspect(packet.data(), packet.size(), vtable, f));
    assert(f.field68 == Presence::Unknown && f.first == Presence::Unknown && f.second == Presence::Unknown);
    packet[0x38] = 0xfe;
    assert(inspect(packet.data(), packet.size(), vtable, f));
    assert(f.field38 == Presence::Unknown);
}
