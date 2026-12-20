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
            (open_end && end < text.size() && identifier_byte(text[end]))) {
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
    if (name.empty() || range.empty() || range.end > text.size()) {
        return 0;
    }
    // The signature ends at a token boundary, so the name is never split by it.
    const analysis::extract::Span signature = facts.defs.signature[def];
    const std::uint32_t split =
        signature.empty() ? range.begin : std::clamp(signature.end, range.begin, range.end);
    const std::string head = erase_own_name(text.substr(range.begin, split - range.begin), name);
    const std::string body = erase_own_name(text.substr(split, range.end - split), name);
    const auto counted =
        std::ranges::count_if(body, [](char c) { return !space_byte(c) && c != marker; });
    if (static_cast<std::size_t>(counted) < min_shape_bytes) {
        return 0;
    }
    const std::uint64_t shape = core::hash64(head + body);
    return shape == 0 ? 1 : shape; // 0 means "no shape"
}

} // namespace ulsp::indexer
