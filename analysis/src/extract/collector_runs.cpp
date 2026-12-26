// Which of the names that one declaration gives a reference in it belongs to.
#include "collector.hpp"
#include "collector_nodes.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <iterator>
#include <string>

namespace ulsp::analysis::extract::detail {

// `var a = f(), b = g()` (Swift): one node, a row of one kind per name. What
// follows a name, up to the next, is that name's; what precedes every name (a
// type, an attribute), each name's.
Collector::NameRuns Collector::name_runs(const Rows& rows) const {
    NameRuns out(scratch_);
    out.run.assign(rows.kept.size(), kNone);
    const auto alike = [&](const RawDef& d, const RawDef& head) {
        return !ts_node_is_null(d.node) && !ts_node_is_null(d.name) &&
               ts_node_eq(d.node, head.node) && d.kind == head.kind;
    };
    for (std::size_t i = 0; i < rows.kept.size();) {
        const auto& head = *rows.kept[i];
        auto j = i + 1;
        while (j < rows.kept.size() && alike(head, head) && alike(*rows.kept[j], head)) {
            ++j;
        }
        if (j - i > 1) {
            NameRuns::Run r{.names_begin = static_cast<std::uint32_t>(out.names.size()),
                            .last = static_cast<std::uint32_t>(j - 1)};
            std::uint32_t end = 0; // of the rows its names have; one too long to give has none
            for (auto k = i; k < j; ++k) {
                out.run[k] = static_cast<std::uint32_t>(out.runs.size());
                out.names.emplace_back(ts_node_start_byte(rows.kept[k]->name),
                                       static_cast<std::uint32_t>(k));
                if (rows.own[k] != kNone && rows.own[k] == rows.emitted[k]) {
                    r.first = std::min(r.first, rows.own[k]);
                    r.count += rows.emitted_count[k];
                    end = rows.own[k] + rows.emitted_count[k];
                }
            }
            r.names_end = static_cast<std::uint32_t>(out.names.size());
            if (r.count == 0) {
                r.first = rows.emitted[i]; // what is around them
                r.count = 1;
            } else if (end - r.first != r.count) {
                throw core::InvariantError("extract::Collector::name_runs",
                                           "the rows of one declaration's " +
                                               std::to_string(r.count) + " names are not one run",
                                           "emit the rows of one node's names one after another");
            }
            std::sort(out.names.begin() + r.names_begin, out.names.end());
            out.runs.push_back(r);
        }
        i = j;
    }
    return out;
}

Collector::Owning Collector::name_owning(const Rows& rows, const NameRuns& runs,
                                         std::uint32_t around, std::uint32_t at) {
    const auto in = runs.run[around];
    if (in == kNone) {
        return {.row = around, .first = rows.emitted[around], .count = rows.emitted_count[around]};
    }
    const auto& r = runs.runs[in];
    const auto begin = runs.names.begin() + r.names_begin;
    const auto end = runs.names.begin() + r.names_end;
    const auto after = std::upper_bound(
        begin, end, at, [](std::uint32_t a, const auto& name) { return a < name.first; });
    if (after == begin) {
        return {.row = r.last, .first = r.first, .count = r.count};
    }
    const auto owner = std::prev(after)->second;
    return {.row = owner, .first = rows.emitted[owner], .count = rows.emitted_count[owner]};
}

} // namespace ulsp::analysis::extract::detail
