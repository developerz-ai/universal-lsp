#include "engine/index/def_shape.hpp"

#include "engine/core/hash.hpp"

#include <algorithm>

namespace ulsp::indexer {
namespace {

constexpr char marker = '\x01';

bool identifier_byte(char c) noexcept {
    const auto u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || u == '_' ||
           u == '$' || u >= 0x80;
}

bool space_byte(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

/// The receivers through which a definition names itself: `self.m`,
/// `this->m`, `Self::m`, PHP `$this->m` / `static::m`, Python `cls.m`.
bool own_receiver(std::string_view word) noexcept {
    return word == "self" || word == "this" || word == "Self" || word == "cls" ||
           word == "static" || word == "$this";
}

/// Whether the name at `at` is a member reached through something other than
/// the definition's own receiver (`client.fetch`, `Type::m`, `f().m`): another
/// object's member that merely shares the name.
bool foreign_member(std::string_view text, std::size_t at) noexcept {
    std::size_t i = at;
    // Lua's `obj:m`, written tight; a spaced `:` is a ternary's or a label's.
    const bool lua =
        i >= 2 && text[i - 1] == ':' && text[i - 2] != ':' && identifier_byte(text[i - 2]);
    if (lua) {
        i -= 1;
    } else {
        while (i > 0 && space_byte(text[i - 1])) {
            --i;
        }
        if (i >= 2 && (text.substr(i - 2, 2) == "->" || text.substr(i - 2, 2) == "::")) {
            i -= 2;
        } else if (i >= 1 && text[i - 1] == '.') {
            i -= 1;
            if (i > 0 && text[i - 1] == '?') {
                --i;
            }
        } else {
            return false; // not a member access
        }
        while (i > 0 && space_byte(text[i - 1])) {
            --i;
        }
    }
    const std::size_t word_end = i;
    while (i > 0 && identifier_byte(text[i - 1])) {
        --i;
    }
    return !own_receiver(text.substr(i, word_end - i));
}

} // namespace

std::string erase_own_name(std::string_view text, std::string_view name) {
    if (name.empty()) {
        return std::string(text);
    }
    // A boundary is checked only on a side where the name itself is an
    // identifier byte: `empty?` ends a token whatever follows it.
    const bool open_start = identifier_byte(name.front());
    const bool open_end = identifier_byte(name.back());
    std::string out;
    out.reserve(text.size());
    std::size_t copied = 0;
    for (std::size_t at = text.find(name); at != std::string_view::npos;
         at = text.find(name, at + 1)) {
        const std::size_t end = at + name.size();
        if (at < copied || (open_start && at > 0 && identifier_byte(text[at - 1])) ||
            (open_end && end < text.size() && identifier_byte(text[end])) ||
            foreign_member(text, at)) {
            continue;
        }
        out.append(text.substr(copied, at - copied));
        out.push_back(marker);
        copied = end;
    }
    out.append(text.substr(copied));
    return out;
}

std::uint64_t def_shape(const analysis::extract::FileFacts& facts, std::uint32_t def,
                        std::string_view text) {
    const std::string_view name = facts.str(facts.defs.name[def]);
    const analysis::extract::Span range = facts.defs.range[def].bytes;
    const analysis::extract::Span declared = facts.defs.name_range[def].bytes;
    if (name.empty() || range.empty() || range.end > text.size() || declared.begin < range.begin ||
        declared.end > range.end) {
        return 0;
    }
    // The declared name goes by its span: its header may qualify it by an
    // owner (`void Store::m`, `fun Store.m`) that no self-reference would use.
    // The signature ends at a token boundary, so no name is split by it.
    const analysis::extract::Span signature = facts.defs.signature[def];
    const std::uint32_t split = std::max(
        declared.end,
        signature.empty() ? range.begin : std::clamp(signature.end, range.begin, range.end));
    const std::string before =
        erase_own_name(text.substr(range.begin, declared.begin - range.begin), name);
    const std::string between =
        erase_own_name(text.substr(declared.end, split - declared.end), name);
    const std::string body = erase_own_name(text.substr(split, range.end - split), name);
    const auto counted =
        std::ranges::count_if(body, [](char c) { return !space_byte(c) && c != marker; });
    if (static_cast<std::size_t>(counted) < min_shape_bytes) {
        return 0;
    }
    const std::uint64_t shape = core::hash64(before + marker + between + body);
    return shape == 0 ? 1 : shape; // 0 means "no shape"
}

} // namespace ulsp::indexer
