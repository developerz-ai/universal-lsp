// The columns of Refs that hold one row per reference, named once: dropping or
// adding rows touches every one of them or shifts one against the others.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_REFS_ROWS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_REFS_ROWS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstddef>

namespace ulsp::analysis::extract::detail {

/// Calls `fn(column)` for each of them. `keyword_labels` and `keyword_calls` hold
/// row numbers, one per label: whoever moves rows moves those too.
template <class Fn>
void each_refs_column(Refs& refs, Fn&& fn) {
    fn(refs.context);
    fn(refs.name);
    fn(refs.range);
    fn(refs.enclosing);
    fn(refs.receiver);
    fn(refs.receiver_is_path);
    fn(refs.receiver_type);
    fn(refs.receiver_via);
    fn(refs.guarded);
    fn(refs.mixin);
}

/// Keeps the rows `kept(row)` says, in order.
template <class Kept>
void keep_refs(Refs& refs, Kept&& kept) {
    each_refs_column(refs, [&](auto& column) {
        std::size_t out = 0;
        for (std::size_t r = 0; r < column.size(); ++r) {
            if (kept(r)) {
                column[out++] = column[r];
            }
        }
        column.resize(out);
    });
}

/// The same of a file whose other facts name rows already. Those move along: keyword labels, the
/// calls they are of, what a call passes, and what C++ knows of it or of a macro's argument. `kept`
/// must keep each.
template <class Kept>
void keep_named_refs(FileFacts& facts, Kept&& kept) {
    auto& refs = facts.refs;
    std::vector<std::uint32_t> moved(refs.size(), kNone);
    std::uint32_t out = 0;
    for (std::uint32_t r = 0; r < moved.size(); ++r) {
        if (kept(r)) {
            moved[r] = out++;
        }
    }
    if (out == moved.size()) {
        return;
    }
    keep_refs(refs, [&](std::size_t r) { return moved[r] != kNone; });
    const auto move = [&moved](std::vector<std::uint32_t>& rows) {
        for (auto& row : rows) {
            row = row == kNone ? kNone : moved[row];
        }
    };
    move(refs.keyword_labels);
    move(refs.keyword_calls);
    if (const auto& cpp = *facts.cpp; !cpp.argument_call.empty() || !cpp.given.ref.empty()) {
        auto& own = facts.cpp.edit();
        move(own.argument_call);
        move(own.given.ref);
    }
    if (!facts.arity->call.empty()) {
        move(facts.arity.edit().call);
    }
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_REFS_ROWS_HPP
