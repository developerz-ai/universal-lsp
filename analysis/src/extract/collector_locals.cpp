// Uses that a local variable of the same name takes (`@reference.local`):
// after `const run = pick()`, `run()` calls nothing the index knows.
#include "collector.hpp"
#include "collector_nodes.hpp"

#include <algorithm>
#include <compare>
#include <span>
#include <utility>

namespace ulsp::analysis::extract::detail {
namespace {

bool has(std::string_view type, std::string_view word) {
    return type.find(word) != std::string_view::npos;
}

/// A definition that declares its name in `scope`, beside the locals there.
struct Declared {
    std::uint32_t scope;
    std::string_view name;
    std::uint32_t at;

    friend auto operator<=>(const Declared&, const Declared&) = default;
};

} // namespace

/// Not hidden is a use whose local is an import, a recorded parameter or a
/// definition, or gets one assigned (`let run; run = () => {}`): those resolve.
/// Nor one with a definition of the name nearer than the local.
void Collector::find_locals(const parse::LocalsIndex& locals) {
    std::pmr::unordered_set<std::uint32_t> known(scratch_); // locals that resolve, by position
    std::pmr::vector<Declared> declared(scratch_);
    const auto from = std::exchange(
        located_, {.defs = defs_.size(), .params = params_.size(), .imports = imports_.size()});
    if (maybe_local_.empty()) {
        return;
    }
    for (const auto& p : std::span(params_).subspan(from.params)) {
        known.insert(ts_node_start_byte(p.name));
    }
    for (const auto& i : std::span(imports_).subspan(from.imports)) {
        if (!ts_node_is_null(i.name)) {
            known.insert(ts_node_start_byte(i.name));
        }
    }
    for (const auto& d : std::span(defs_).subspan(from.defs)) {
        // `exports.run = ...`, `{ run: ... }`, a method: no bare name means them.
        if (d.kind == DefKind::method || d.kind == DefKind::field ||
            !ts_node_is_null(d.qualifier) || has(ts_node_type(d.name), "property")) {
            continue;
        }
        const auto at = ts_node_start_byte(d.name);
        const std::string_view type = ts_node_type(d.node);
        if (const auto* local = locals.inner_definition(d.name, source_);
            local != nullptr && (local->position == at || has(type, "assignment"))) {
            known.insert(local->position);
        }
        if (has(type, "declar")) {
            declared.push_back(
                {locals.scope_around(d.node), parse::node_text(d.name, source_), at});
        }
    }
    std::ranges::sort(declared);
    for (const auto& use : maybe_local_) {
        const auto* local = locals.inner_definition(use, source_);
        if (local == nullptr || known.contains(local->position)) {
            continue;
        }
        const auto at = ts_node_start_byte(use);
        // Between the local and the use, from the innermost scope out.
        const auto nearer = [&](std::uint32_t scope) {
            const auto after = scope == local->scope ? local->position : 0;
            const auto d = std::ranges::lower_bound(declared, Declared{scope, local->name, after});
            return d != declared.end() && d->scope == scope && d->name == local->name && d->at < at;
        };
        auto scope = locals.scope_at(at);
        while (scope != local->scope && !nearer(scope)) {
            scope = locals.scopes()[scope].parent;
        }
        if (scope == local->scope && !nearer(scope)) {
            hidden_.insert(span_key(use));
        }
    }
    maybe_local_.clear();
}

} // namespace ulsp::analysis::extract::detail
