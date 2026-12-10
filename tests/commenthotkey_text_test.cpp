#include "modules/misc/commenthotkey_text.hpp"

#include <cassert>
#include <cstddef>
#include <string>

using namespace bettertools::commenttext;

namespace {

// True when `value` ends on a complete UTF-8 sequence (no dangling lead byte).
bool endsOnCharacterBoundary(const std::string& value) {
    std::size_t index = value.size();
    while (index > 0 && (static_cast<unsigned char>(value[index - 1]) & 0xC0u) == 0x80u) {
        --index;
    }
    if (index == 0) return true;
    const auto lead = static_cast<unsigned char>(value[index - 1]);
    std::size_t expected = 1;
    if ((lead & 0xE0u) == 0xC0u) expected = 2;
    else if ((lead & 0xF0u) == 0xE0u) expected = 3;
    else if ((lead & 0xF8u) == 0xF0u) expected = 4;
    return value.size() - (index - 1) == expected;
}

} // namespace

int main() {
    // Trimming.
    assert(trim("") == "");
    assert(trim("   ") == "");
    assert(trim("  hello  ") == "hello");
    assert(trim("\n\tvalue\r\n") == "value");

    // Control characters cannot survive into a single-line chat packet.
    assert(normalize("") == "");
    assert(normalize("   ") == "");
    assert(normalize("  GG\n well played \t") == "GG  well played");
    assert(normalize("line1\r\nline2") == "line1 line2");
    assert(normalize(std::string("null\0inside", 11)) == "null inside");
    assert(normalize("مرحبا") == "مرحبا");

    // Long comments are capped at MaxCommentBytes.
    assert(normalize(std::string(300, 'a')).size() == MaxCommentBytes);

    // ... without splitting a multi-byte character: 100 three-byte characters
    // are 300 bytes, so only 85 whole characters (255 bytes) fit under the
    // 256-byte cap.
    const std::string wideLetter = "中";
    std::string longWide;
    for (int i = 0; i < 100; ++i) longWide += wideLetter;
    const std::string capped = normalize(longWide);
    assert(capped.size() == 255);
    assert(endsOnCharacterBoundary(capped));

    // Button labels: comment text, fallback when empty, UTF-8 safe cap.
    assert(label("GG", "Comment 1") == "GG");
    assert(label("  ", "Comment 2") == "Comment 2");
    assert(label("", "Comment 3") == "Comment 3");
    assert(label("  spaced out  ", "Comment 4") == "spaced out");
    assert(label(std::string(64, 'x'), "Comment 5").size() == MaxLabelBytes);

    std::string longLabel;
    for (int i = 0; i < 11; ++i) longLabel += wideLetter; // 33 bytes
    const std::string fitted = label(longLabel, "Comment 6");
    assert(fitted.size() == 30);
    assert(endsOnCharacterBoundary(fitted));
    assert(fitted == longLabel.substr(0, 30));
}
