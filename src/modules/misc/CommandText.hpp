#pragma once

#include <string>
#include <string_view>

namespace bettertools::commands {
inline std::string normalize(std::string_view input) {
    constexpr std::size_t maxLength = 1024;
    if (input.size() > maxLength || input.find_first_of(std::string_view("\r\n\0", 3)) != input.npos) return {};
    const auto first = input.find_first_not_of(" \t");
    if (first == input.npos) return {};
    input.remove_prefix(first);
    const auto last = input.find_last_not_of(" \t");
    input = input.substr(0, last + 1);
    if (input.find_first_not_of("/ \t") == input.npos) return {};
    if (input.front() == '/') return std::string(input);
    if (input.size() >= maxLength) return {};
    return '/' + std::string(input);
}
}
