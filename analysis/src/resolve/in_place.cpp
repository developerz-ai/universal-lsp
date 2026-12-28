#include "in_place.hpp"

#include "analysis/extract/type_hints.hpp"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

Outcome member_in_place(const FileRecord& record, const TypeIn& in, Sid name,
                        extract::RefContext context) {
    const auto& defs = record.surface().defs;
    const auto [from, length] = extract::in_place(in.type);
    const auto begin = from + (in.enclosing == extract::kNone
                                   ? 0
                                   : std::int64_t{defs.name_range[in.enclosing].bytes.begin});
    const auto at = [&](std::uint32_t def) -> std::int64_t { return defs.range[def].bytes.begin; };
    std::vector<SymRef> found;
    // In the order of the file: a file of a thousand `{ id: Id }` is not read through for each.
    const auto rows = record.by_name.find(name);
    for (auto row = std::ranges::lower_bound(rows, begin, {}, at);
         row != rows.end() && at(*row) < begin + length; ++row) {
        const auto around = defs.parent[*row];
        const bool nested = around != extract::kNone && at(around) >= begin; // of a type in it
        if (!nested && accepts(context, defs.kind[*row])) {
            found.push_back({in.file, *row});
        }
    }
    const bool overloads = found.size() > 1;
    auto out = Outcome::of(std::move(found), graph::Provenance::resolved);
    out.closed = overloads;
    return out;
}

} // namespace ulsp::analysis::resolve
