// Uses that a local variable of the same name takes (`@reference.local`):
// after `const run = pick()`, `run()` calls nothing the index knows.
#include "collector.hpp"
#include "collector_nodes.hpp"

#include <algorithm>

namespace ulsp::analysis::extract::detail {

void Collector::find_locals(const parse::LocalsIndex& locals) {
    for (const auto& use : maybe_local_) {
        for (const auto& d : locals.inner_definitions(use, source_)) {
            const auto [begin, end] = locals.extent(d);
            local_uses_.push_back(
                {span_key(use),
                 (std::uint64_t{d.position} << 32U) | (d.position + d.name.size()),
                 {begin, end},
                 d.name});
        }
    }
    maybe_local_.clear();
}

/// The uses that mean a local variable. Not one that is a definition itself or
/// gets one assigned (`let run; run = () => {}`), nor an import or a recorded
/// parameter: those resolve.
std::pmr::unordered_set<std::uint64_t> Collector::hidden_uses(const Rows& rows) const {
    std::pmr::unordered_set<std::uint64_t> owned(scratch_);
    std::pmr::unordered_set<std::uint64_t> hidden(scratch_);
    if (local_uses_.empty()) {
        return hidden;
    }
    for (const auto& p : params_) {
        owned.insert(span_key(p.name));
    }
    for (const auto& i : imports_) {
        if (!ts_node_is_null(i.name)) {
            owned.insert(span_key(i.name));
        }
    }
    std::pmr::unordered_multimap<std::string_view, std::uint32_t> defined(scratch_);
    for (const auto* d : rows.kept) {
        defined.emplace(parse::node_text(d->name, source_), ts_node_start_byte(d->name));
    }
    for (const auto& u : local_uses_) {
        hidden.insert(u.use);
    }
    for (const auto& u : local_uses_) {
        const auto assigned = [&] {
            const auto [first, last] = defined.equal_range(u.name);
            return std::any_of(first, last, [&](const auto& d) {
                return u.scope.begin <= d.second && d.second < u.scope.end;
            });
        };
        if (owned.contains(u.local) || assigned()) {
            hidden.erase(u.use);
        }
    }
    return hidden;
}

} // namespace ulsp::analysis::extract::detail
