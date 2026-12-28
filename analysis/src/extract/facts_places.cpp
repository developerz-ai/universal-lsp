// What a byte of a file is in: a snippet, a quoted program, what a macro is given, a definition.
#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string_view>

namespace ulsp::analysis::extract {
namespace {

/// The row of FileFacts::snippets that holds byte `at`, or kNone.
std::uint32_t snippet_row(const FileFacts& facts, std::uint32_t at) {
    const auto& all = facts.snippets;
    const auto next = std::ranges::upper_bound(all, at, {}, &Span::begin);
    return next == all.begin() || std::prev(next)->end <= at
               ? kNone
               : static_cast<std::uint32_t>(next - all.begin() - 1);
}

} // namespace

std::string_view FileFacts::language_at(std::uint32_t at) const {
    const auto row = snippet_row(*this, at);
    return row == kNone ? std::string_view(language) : str(snippet_languages[row]);
}

std::uint32_t FileFacts::quoted_at(std::uint32_t at) const {
    const auto row = snippets.empty() || language == kDocument ? kNone : snippet_row(*this, at);
    return row == kNone ? kNone : snippet_languages[row].offset;
}

Span FileFacts::quote_around(std::uint32_t at) const {
    return quoted_at(at) == kNone ? Span{} : snippets[snippet_row(*this, at)];
}

std::uint32_t GivenItems::around(std::uint32_t at) const {
    const auto next = std::ranges::upper_bound(text, at, {}, &Span::begin);
    auto call = next == text.begin() ? kNone : static_cast<std::uint32_t>(next - text.begin() - 1);
    while (call != kNone && text[call].end <= at) {
        call = outer[call];
    }
    return call;
}

std::uint32_t definition_at(const FileFacts& facts, std::uint32_t at) {
    const auto& defs = facts.defs;
    const auto next =
        std::ranges::upper_bound(defs.range, at, {}, [](const Range& r) { return r.bytes.begin; });
    auto d = next == defs.range.begin() ? kNone
                                        : static_cast<std::uint32_t>(next - defs.range.begin() - 1);
    while (d != kNone && defs.range[d].bytes.end <= at) {
        d = defs.parent[d];
    }
    return d;
}

} // namespace ulsp::analysis::extract
