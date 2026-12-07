#include "analysis/extract/symbol_key.hpp"

#include "engine/core/error.hpp"

#include <array>
#include <string>

namespace ulsp::analysis::extract {
namespace {

// Unit separator: cannot appear in a path or an identifier, so the fields of
// a key can never shift into each other ("a" + "b.c" vs "a.b" + "c").
constexpr char kSep = '\x1f';

} // namespace

SymbolKey SymbolKey::make(std::string_view path, std::string_view qualified_name, DefKind kind,
                          std::uint32_t ordinal) {
    if (path.empty() || path.front() == '/' || path.find('\\') != std::string_view::npos ||
        (path.size() > 1 && path[1] == ':')) {
        throw core::InvariantError("extract::SymbolKey::make",
                                   "path '" + std::string(path) +
                                       "' is not workspace-relative with '/' separators",
                                   "pass the workspace-relative path from the file table");
    }
    if (qualified_name.empty()) {
        throw core::InvariantError(
            "extract::SymbolKey::make",
            "empty qualified name for a key in '" + std::string(path) + "'",
            "keys are made from extracted definitions, which always have a name");
    }
    std::string canonical;
    canonical.reserve(path.size() + qualified_name.size() + 24);
    canonical.append(path);
    canonical += kSep;
    canonical.append(qualified_name);
    canonical += kSep;
    canonical.append(to_string(kind));
    canonical += kSep;
    canonical.append(std::to_string(ordinal));
    return SymbolKey(std::move(canonical));
}

std::string SymbolKey::handle(unsigned hex_digits) const {
    if (hex_digits == 0 || hex_digits > 32) {
        throw core::InvariantError("extract::SymbolKey::handle",
                                   "handle length " + std::to_string(hex_digits) +
                                       " outside [1, 32]",
                                   "a handle is at most the 128-bit hash");
    }
    constexpr std::array<char, 16> kHex{'0', '1', '2', '3', '4', '5', '6', '7',
                                        '8', '9', 'a', 'b', 'c', 'd', 'e', 'f'};
    const auto h = hash();
    std::string out = "#";
    for (unsigned i = 0; i < hex_digits; ++i) {
        const std::uint64_t word = i < 16 ? h.high : h.low;
        const unsigned shift = 60 - 4 * (i % 16);
        out += kHex.at((word >> shift) & 0xFU);
    }
    return out;
}

std::vector<SymbolKey> symbol_keys(std::string_view path, const FileFacts& facts) {
    std::vector<SymbolKey> keys;
    keys.reserve(facts.defs.size());
    for (std::size_t i = 0; i < facts.defs.size(); ++i) {
        keys.push_back(SymbolKey::make(path, facts.str(facts.defs.qualified_name[i]),
                                       facts.defs.kind[i], facts.defs.ordinal[i]));
    }
    return keys;
}

} // namespace ulsp::analysis::extract
