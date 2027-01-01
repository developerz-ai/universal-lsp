#include "in_place.hpp"

#include "analysis/extract/type_hints.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

namespace {

/// The bytes of the file from `begin` up to `end`.
struct Place {
    std::int64_t begin = 0;
    std::int64_t end = 0;
};

Place place_of(const extract::Defs& defs, const TypeIn& in) {
    const auto [from, length] = extract::in_place(in.type);
    const auto begin = from + (in.enclosing == extract::kNone
                                   ? 0
                                   : std::int64_t{defs.name_range[in.enclosing].bytes.begin});
    return {.begin = begin, .end = begin + length};
}

} // namespace

Outcome member_in_place(const FileRecord& record, const TypeIn& in, Sid name,
                        extract::RefContext context) {
    const auto& defs = record.surface().defs;
    const auto [begin, end] = place_of(defs, in);
    const auto at = [&](std::uint32_t def) -> std::int64_t { return defs.range[def].bytes.begin; };
    std::vector<SymRef> found;
    // In the order of the file: a file of a thousand `{ id: Id }` is not read through for each.
    const auto rows = record.by_name.find(name);
    for (auto row = std::ranges::lower_bound(rows, begin, {}, at);
         row != rows.end() && at(*row) < end; ++row) {
        const auto around = defs.parent[*row];
        const bool nested = around != extract::kNone && at(around) >= begin; // of a type in it
        const auto kind = defs.kind[*row];
        if (!nested &&
            (record.members_only ? cpp_accepts(context, kind) : accepts(context, kind))) {
            found.push_back({in.file, *row});
        }
    }
    const bool overloads = found.size() > 1;
    auto out = Outcome::of(std::move(found), graph::Provenance::resolved);
    out.closed = overloads;
    return out;
}

std::uint32_t holder_in_place(const FileRecord& record, const TypeIn& in) {
    const auto& defs = record.surface().defs;
    const auto [begin, end] = place_of(defs, in);
    const auto first = std::ranges::lower_bound(
        defs.range, begin, {}, [](const extract::Range& r) { return std::int64_t{r.bytes.begin}; });
    return first == defs.range.end() || first->bytes.begin >= end
               ? extract::kNone
               : defs.parent[static_cast<std::uint32_t>(first - defs.range.begin())];
}

} // namespace ulsp::analysis::resolve
