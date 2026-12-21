#include "engine/index/def_shape.hpp"

#include "engine/core/hash.hpp"

#include <algorithm>
#include <utility>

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

constexpr std::size_t none = std::string_view::npos;

/// Where the member-access operator right before `at` starts (`.`, `?.`,
/// `->`, `::`, spaces around it allowed; Lua's `obj:m` only written tight);
/// `none` when `at` is not a member.
std::size_t access_before(std::string_view text, std::size_t at) noexcept {
    if (at >= 2 && text[at - 1] == ':' && text[at - 2] != ':' && identifier_byte(text[at - 2])) {
        return at - 1; // a spaced `:` is a ternary's, a label's or a keyword argument's
    }
    std::size_t i = at;
    while (i > 0 && space_byte(text[i - 1])) {
        --i;
    }
    if (i >= 2 && (text.substr(i - 2, 2) == "->" || text.substr(i - 2, 2) == "::")) {
        return i - 2;
    }
    if (i >= 1 && text[i - 1] == '.') {
        return i >= 2 && text[i - 2] == '?' ? i - 2 : i - 1;
    }
    return none;
}

/// The identifier ending at `end` (spaces before `end` skipped), as [begin, end).
std::pair<std::size_t, std::size_t> word_before(std::string_view text, std::size_t end) noexcept {
    while (end > 0 && space_byte(text[end - 1])) {
        --end;
    }
    std::size_t begin = end;
    while (begin > 0 && identifier_byte(text[begin - 1])) {
        --begin;
    }
    return {begin, end};
}

/// Whether the name at `at` names the definition itself: bare, or reached
/// through a receiver chain made only of its own receivers and its owners'
/// names, maybe from the global qualifier (`self.m`, `C.m`, `::ns::C::m`).
/// Anything else in the chain (`client.self.m`, `D::m`, `f().m`, `super.m`)
/// makes it another thing's member that merely shares the name.
bool self_reference(std::string_view text, std::size_t at, const Owner& owner) {
    bool qualified = false;
    for (std::size_t i = at;;) {
        const std::size_t op = access_before(text, i);
        if (op == none) {
            return true;
        }
        const auto [begin, end] = word_before(text, op);
        const std::string_view word = text.substr(begin, end - begin);
        if (word.empty()) {
            // `::m`: the global qualifier, unless an expression ends there (`T<U>::m`).
            const bool global = text.substr(op, 2) == "::" &&
                                (end == 0 || (text[end - 1] != ')' && text[end - 1] != ']' &&
                                              text[end - 1] != '>'));
            return global && (owner.global || qualified);
        }
        if (!own_receiver(word) && std::ranges::find(owner.types, word) == owner.types.end()) {
            return false;
        }
        qualified = true;
        i = begin;
    }
}

} // namespace

std::string erase_own_name(std::string_view text, std::string_view name, const Owner& owner) {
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
            !self_reference(text, at, owner)) {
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
    // Its owners: the definitions around it, and what its header qualifies the
    // declared name by (`void Store::m`, `fun Store.m`, `def self.m`).
    Owner owner;
    for (std::uint32_t p = facts.defs.parent[def]; p != analysis::extract::kNone;
         p = facts.defs.parent[p]) {
        owner.types.push_back(facts.str(facts.defs.name[p]));
    }
    const std::string_view header = text.substr(range.begin, declared.begin - range.begin);
    bool qualified = false;
    for (std::size_t at = header.size();;) {
        const std::size_t op = access_before(header, at);
        if (op == none) {
            break;
        }
        const auto [begin, end] = word_before(header, op);
        if (begin == end) {
            break;
        }
        owner.types.push_back(header.substr(begin, end - begin));
        qualified = true;
        at = begin;
    }
    // `::m` names a free function at file scope, and nothing else.
    owner.global = facts.defs.parent[def] == analysis::extract::kNone && !qualified;
    // The declared name goes by its span: no self-reference spells its header's
    // qualifier. The signature ends at a token boundary, so no name is split by it.
    const analysis::extract::Span signature = facts.defs.signature[def];
    const std::uint32_t split = std::max(
        declared.end,
        signature.empty() ? range.begin : std::clamp(signature.end, range.begin, range.end));
    const std::string before = erase_own_name(header, name, owner);
    const std::string between =
        erase_own_name(text.substr(declared.end, split - declared.end), name, owner);
    const std::string body = erase_own_name(text.substr(split, range.end - split), name, owner);
    const auto counted =
        std::ranges::count_if(body, [](char c) { return !space_byte(c) && c != marker; });
    if (static_cast<std::size_t>(counted) < min_shape_bytes) {
        return 0;
    }
    const std::uint64_t shape = core::hash64(before + marker + between + body);
    return shape == 0 ? 1 : shape; // 0 means "no shape"
}

} // namespace ulsp::indexer
