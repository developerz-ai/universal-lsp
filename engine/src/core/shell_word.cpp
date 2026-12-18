#include "engine/core/shell_word.hpp"

#include <cstddef>

namespace ulsp::core {

std::string shell_word(std::string_view word) {
    constexpr std::string_view safe = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                      "0123456789/._-@+:=,";
    if (!word.empty() && word.find_first_not_of(safe) == std::string_view::npos) {
        return std::string(word);
    }
    std::string out = "'";
    for (const char c : word) {
        out += c == '\'' ? std::string("'\\''") : std::string(1, c);
    }
    return out + "'";
}

std::string powershell_word(std::string_view word) {
    // Each ends a single-quoted string in PowerShell: ' and U+2018..U+201B (UTF-8
    // E2 80 98..9B). Doubling one keeps it inside.
    std::string out = "'";
    for (std::size_t i = 0; i < word.size(); ++i) {
        const std::string_view rest = word.substr(i);
        const bool typographic = rest.size() >= 3 && rest.starts_with("\xE2\x80") &&
                                 static_cast<unsigned char>(rest[2]) >= 0x98 &&
                                 static_cast<unsigned char>(rest[2]) <= 0x9B;
        if (word[i] == '\'') {
            out += "''";
        } else if (typographic) {
            out.append(rest.substr(0, 3)).append(rest.substr(0, 3));
            i += 2;
        } else {
            out += word[i];
        }
    }
    return out + "'";
}

} // namespace ulsp::core
