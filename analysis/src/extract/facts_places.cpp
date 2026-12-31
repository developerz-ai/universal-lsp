// What a byte of a file is in: a snippet, a quoted program, what a macro is given, a definition;
// and the variable that a name means there.
#include "analysis/extract/definitions_around.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/python_names.hpp"
#include "analysis/extract/vocabulary.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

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

std::uint32_t FileFacts::parameter(std::uint32_t owner, std::string_view name) const noexcept {
    const auto [first, last] = std::ranges::equal_range(params.owner, owner);
    for (auto it = first; it != last; ++it) {
        const auto p = static_cast<std::uint32_t>(it - params.owner.begin());
        if (str(params.name[p]) == name) {
            return p;
        }
    }
    return kNone;
}

VisibleBinding FileFacts::binding_at(std::span<const std::uint32_t> rows, std::uint32_t enclosing,
                                     std::uint32_t offset) const {
    const auto region = [&](std::uint32_t row) {
        return bindings.region.empty() ? Span{} : bindings.region[row];
    };
    const auto program = quoted_at(offset);
    const bool python = language == "python";
    const auto sees = [&](std::uint32_t scope) {
        if (python && scope != kNone && names_type(defs.kind[scope])) {
            return class_seen_from(*this, offset, enclosing) == scope;
        }
        auto p = enclosing;
        while (p != scope && p != kNone) {
            p = defs.parent[p];
        }
        return p == scope;
    };
    // Where a name is declared twice in one function, the innermost block or
    // closure around the use has it.
    const auto width = [&](std::uint32_t row) {
        const auto r = region(row);
        return r.empty() ? kNone : r.end - r.begin;
    };
    std::uint32_t best = kNone; // set by the first visible row: any depth is over -1
    int best_depth = -1;
    bool ambiguous = false;
    for (const auto row : rows) {
        const auto scope = bindings.scope[row];
        if (const auto r = region(row);
            !sees(scope) || (!r.empty() && (offset < r.begin || offset >= r.end)) ||
            (program != kNone && (r.empty() || quoted_at(r.begin) != program))) {
            continue; // around a quoted program there are no variables of its own
        }
        int depth = 0;
        for (auto p = scope; p != kNone; p = defs.parent[p]) {
            ++depth;
        }
        if (depth > best_depth || (depth == best_depth && width(row) < width(best))) {
            best = row;
            best_depth = depth;
            ambiguous = false;
        } else if (depth == best_depth && width(row) == width(best) &&
                   str(bindings.type[row]) != str(bindings.type[best])) {
            // One block assigns the name values of different types: which one
            // the use sees is not known here.
            ambiguous = true;
        }
    }
    if (best == kNone) {
        return {};
    }
    const bool untyped = ambiguous || bindings.type[best].length == 0;
    return {.row = untyped ? std::nullopt : std::optional(best), .visible = true};
}

std::uint32_t GivenItems::around(std::uint32_t at) const {
    const auto next = std::ranges::upper_bound(text, at, {}, &Span::begin);
    auto call = next == text.begin() ? kNone : static_cast<std::uint32_t>(next - text.begin() - 1);
    while (call != kNone && text[call].end <= at) {
        call = outer[call];
    }
    return call;
}

/// The definition that begins last at or before `at` and has it, or the nearest of those around
/// that one, by `outer`, which has.
static std::uint32_t innermost(const Defs& defs, const std::vector<std::uint32_t>& outer,
                               std::uint32_t at) {
    const auto next =
        std::ranges::upper_bound(defs.range, at, {}, [](const Range& r) { return r.bytes.begin; });
    auto d = next == defs.range.begin() ? kNone
                                        : static_cast<std::uint32_t>(next - defs.range.begin() - 1);
    while (d != kNone && defs.range[d].bytes.end <= at) {
        d = outer[d];
    }
    return d;
}

std::uint32_t definition_at(const FileFacts& facts, std::uint32_t at) {
    return innermost(facts.defs, facts.defs.parent, at);
}

DefinitionsAround::DefinitionsAround(const Defs& defs) : defs_(&defs) {
    outer_.reserve(defs.size());
    std::vector<std::uint32_t> open; // those around the place it is at, and what they end before
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        while (!open.empty() && defs.range[open.back()].bytes.end <= defs.range[d].bytes.begin) {
            open.pop_back();
        }
        outer_.push_back(open.empty() ? kNone : open.back());
        open.push_back(d);
    }
}

std::uint32_t DefinitionsAround::at(std::uint32_t offset) const {
    return innermost(*defs_, outer_, offset);
}

} // namespace ulsp::analysis::extract
