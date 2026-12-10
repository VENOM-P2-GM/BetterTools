#pragma once

// Text helpers shared by the Comment Hotkey module and its unit test.
//
// Chat messages travel through a TextPacket, so they must be a single line of
// printable text and reasonably short. Keeping the normalization here (instead
// of inside the module) makes the exact behaviour testable without pulling in
// the launcher headers.

#include <cstddef>
#include <string>
#include <string_view>

namespace bettertools::commenttext {

// Maximum number of bytes a comment may contain (UTF-8 bytes, not characters).
// The settings menu text field is capped as well; this is the last line of
// defence for configs edited by hand.
inline constexpr std::size_t MaxCommentBytes = 256;

// The launcher draws a button label in a fixed-width TextView. Labels longer
// than this are truncated on a UTF-8 character boundary.
inline constexpr std::size_t MaxLabelBytes = 32;

// Removes leading and trailing ASCII whitespace.
inline std::string trim(std::string_view value) {
    std::size_t begin = 0;
    while (begin < value.size() &&
           (value[begin] == ' ' || value[begin] == '\t' || value[begin] == '\n' ||
            value[begin] == '\r' || value[begin] == '\f' || value[begin] == '\v')) {
        ++begin;
    }
    std::size_t end = value.size();
    while (end > begin &&
           (value[end - 1] == ' ' || value[end - 1] == '\t' || value[end - 1] == '\n' ||
            value[end - 1] == '\r' || value[end - 1] == '\f' || value[end - 1] == '\v')) {
        --end;
    }
    return std::string(value.substr(begin, end - begin));
}

// Shortens `value` to at most `maxBytes` bytes without splitting a UTF-8
// sequence. When the byte at the limit is a continuation byte, the character
// that straddles the limit is dropped completely.
inline void truncateUtf8(std::string& value, std::size_t maxBytes) {
    if (value.size() <= maxBytes) return;
    std::size_t end = maxBytes;
    while (end > 0 && (static_cast<unsigned char>(value[end]) & 0xC0u) == 0x80u) {
        --end;
    }
    value.resize(end);
}

// Turns arbitrary config text into a safe single-line chat message:
//   * every control character (newline, tab, NUL, ...) becomes a space, so a
//     multi-line paste cannot break the packet's single-line contract;
//   * surrounding whitespace is removed;
//   * the result is capped at MaxCommentBytes without splitting a character.
// Returns an empty string when nothing printable is left.
inline std::string normalize(std::string_view value) {
    std::string result;
    result.reserve(value.size() < MaxCommentBytes ? value.size() : MaxCommentBytes);

    for (const char ch : value) {
        const auto byte = static_cast<unsigned char>(ch);
        if (byte < 0x20u || byte == 0x7Fu) {
            // Carriage returns are dropped (not replaced) so CRLF pastes turn
            // into a single space instead of two.
            if (ch != '\r') result.push_back(' ');
        } else {
            result.push_back(ch);
        }
    }

    result = trim(result);
    truncateUtf8(result, MaxCommentBytes);
    // Truncation can leave a trailing space behind.
    return trim(result);
}

// Label shown on the launcher overlay button: the comment text itself, capped
// for the fixed-width TextView, or `fallback` when the comment is empty.
inline std::string label(std::string_view text, std::string_view fallback) {
    std::string value = trim(text);
    if (value.empty()) return std::string(fallback);
    truncateUtf8(value, MaxLabelBytes);
    return value;
}

} // namespace bettertools::commenttext
