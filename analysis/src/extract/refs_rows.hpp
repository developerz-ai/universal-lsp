// The columns of Refs that hold one row per reference, named once: dropping or
// adding rows touches every one of them or shifts one against the others.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_REFS_ROWS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_REFS_ROWS_HPP

#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Calls `fn(column)` for each row-aligned column present. `keyword_labels` and
/// `keyword_calls` hold row numbers, one per label: whoever moves rows moves those too.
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
    if (!refs.csharp_identity.empty()) {
        fn(refs.csharp_identity);
    }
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

/// `moved[row]` is where a reference row went: what other facts say of rows moves along, keyword
/// labels, the calls they are of, what a call passes, and what C++ knows of it or of a macro's
/// argument. Each of those rows is still there.
inline void move_named_rows(FileFacts& facts, const std::vector<std::uint32_t>& moved) {
    const auto move = [&moved](std::vector<std::uint32_t>& rows) {
        for (auto& row : rows) {
            row = row == kNone ? kNone : moved[row];
        }
    };
    move(facts.refs.keyword_labels);
    move(facts.refs.keyword_calls);
    if (const auto& cpp = *facts.cpp; !cpp.argument_call.empty() || !cpp.given.ref.empty()) {
        auto& own = facts.cpp.edit();
        move(own.argument_call);
        move(own.given.ref);
    }
    if (!facts.arity->call.empty()) {
        move(facts.arity.edit().call);
    }
}

/// keep_refs() of a file whose other facts name rows already. `kept` must keep each of those.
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
    move_named_rows(facts, moved);
}

/// A reference that no query found, to stand behind row `behind`.
struct NewRef {
    std::uint32_t behind = 0;
    RefContext context{};
    StrRef name;
    Range range;
    std::uint32_t enclosing = kNone;
    StrRef receiver;
    StrRef type; // Refs::receiver_type
    TypeVia via = TypeVia::none;
    std::uint8_t guarded = 0;
};

/// Puts each of `added` where it is to stand; several behind one row keep their order.
inline void insert_refs(FileFacts& facts, std::vector<NewRef> added) {
    if (added.empty()) {
        return;
    }
    std::ranges::stable_sort(added, {}, &NewRef::behind);
    auto& refs = facts.refs;
    const auto old = static_cast<std::uint32_t>(refs.size());
    const bool identities = !refs.csharp_identity.empty();
    for (const NewRef& each : added) {
        refs.context.push_back(each.context);
        refs.name.push_back(each.name);
        refs.range.push_back(each.range);
        refs.enclosing.push_back(each.enclosing);
        refs.receiver.push_back(each.receiver);
        refs.receiver_is_path.push_back(0);
        refs.receiver_type.push_back(each.type);
        refs.receiver_via.push_back(each.via);
        refs.guarded.push_back(each.guarded);
        refs.mixin.push_back(0);
        if (identities) {
            refs.csharp_identity.emplace_back();
        }
    }
    std::vector<std::uint32_t> order; // which row stands at each place
    std::vector<std::uint32_t> moved(old);
    order.reserve(refs.size());
    std::uint32_t next = 0; // in `added`
    for (std::uint32_t r = 0; r < old; ++r) {
        moved[r] = static_cast<std::uint32_t>(order.size());
        order.push_back(r);
        for (; next < added.size() && added[next].behind == r; ++next) {
            order.push_back(old + next);
        }
    }
    each_refs_column(refs, [&order](auto& column) {
        if (column.empty()) {
            return;
        }
        auto before = column;
        for (std::size_t at = 0; at < order.size(); ++at) {
            column[at] = before[order[at]];
        }
    });
    move_named_rows(facts, moved);
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_REFS_ROWS_HPP
