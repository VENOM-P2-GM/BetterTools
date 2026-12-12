#include "modules/misc/commentkey_build_id.hpp"
#include <array>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>
using namespace bettertools::commentkey;
int main() {
    std::vector<unsigned char> note(12 + 4 + 20);
    std::uint32_t n = 4, d = 20, type = 3;
    std::memcpy(note.data(), &n, 4);
    std::memcpy(note.data() + 4, &d, 4);
    std::memcpy(note.data() + 8, &type, 4);
    std::memcpy(note.data() + 12, "GNU\0", 4);
    std::memcpy(note.data() + 16, SupportedBuildId.data(), 20);
    assert(hasSupportedBuildId(note.data(), note.size()));
    assert(!hasSupportedBuildId(note.data(), note.size() - 1));
    note.back() ^= 1;
    assert(!hasSupportedBuildId(note.data(), note.size()));
    std::memcpy(note.data() + 4, "\xff\xff\xff\xff", 4);
    assert(!hasSupportedBuildId(note.data(), note.size()));
    assert(!hasSupportedBuildId(nullptr, 0));
}
