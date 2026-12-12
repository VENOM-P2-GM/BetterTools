#include "modules/misc/commentkey_packet_layout.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <memory>
#include <utility>

namespace layout = bettertools::commentkey::packet12670;
struct FakeString {
    std::array<char, 24> data{};
    static inline int destroyed = 0;
    FakeString() = default;
    explicit FakeString(char c) { data[0] = c; }
    FakeString(const FakeString&) = delete;
    FakeString(FakeString&& other) noexcept : data(other.data) { other.data[0] = 0; }
    ~FakeString() { ++destroyed; }
};
static_assert(sizeof(FakeString) == 24);

int main() {
    alignas(8) std::array<unsigned char, layout::MinPacketSize> storage{};
    auto* first = std::construct_at(reinterpret_cast<FakeString*>(storage.data() + layout::FirstStringOffset), 'x');
    auto before = FakeString::destroyed;
    assert(layout::prepareChat(storage.data(), storage.size(), FakeString('a'), FakeString('b')));
    assert(FakeString::destroyed >= before + 1);
    assert(storage[layout::VariantOffset] == layout::ChatType);
    std::uint32_t index;
    std::memcpy(&index, storage.data() + layout::DiscriminatorOffset, sizeof(index));
    assert(index == layout::AuthorAndMessage);
    first = std::launder(first);
    auto* second = std::launder(reinterpret_cast<FakeString*>(storage.data() + layout::SecondStringOffset));
    assert(first->data[0] == 'a');
    assert(second->data[0] == 'b');
    assert(!layout::prepareChat(storage.data(), storage.size(), FakeString('c'), FakeString('d')));
    assert(first->data[0] == 'a' && second->data[0] == 'b');
    assert(!layout::prepareChat(nullptr, 0, FakeString('a'), FakeString('b')));
    assert(!layout::prepareChat(storage.data(), 10, FakeString('a'), FakeString('b')));
    std::destroy_at(second);
    std::destroy_at(first);
}
