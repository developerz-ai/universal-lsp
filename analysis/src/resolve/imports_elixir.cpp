// Elixir names modules whole: `Repo.get` is `Shop.Repo.get` only through
// `alias Shop.Repo`, and `Totals` is `Shop.Orders.Totals` only where that
// module is nested in this file. `String` is never `Shop.Orders.String`.
#include "imports.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <string>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

bool module_kind(DefKind kind) {
    return kind == DefKind::module || kind == DefKind::interface;
}

} // namespace

ImportResolution detail::resolve_elixir(const ImportRequest& r, const Workspace& ws) {
    ImportResolution out;
    out.original = std::string(r.spec);
    if (r.bound.empty()) { // `alias Shop.Repo`; `as: Store` is a bound name
        out.implicit_binding = std::string(r.spec.substr(r.spec.rfind('.') + 1));
    }
    if (const auto sid = ws.strings.find(r.spec)) {
        for (const auto& e : ws.names.by_qname(*sid)) {
            if (module_kind(e.kind) && ws.records[e.ref.file].language == r.language &&
                std::ranges::find(out.targets, e.ref.file) == out.targets.end()) {
                out.targets.push_back(e.ref.file);
            }
        }
    }
    out.external = out.targets.empty();
    return out;
}

bool Lookup::elixir_module_name(std::string_view text) const {
    return self_.language == "elixir" && !text.empty() && text.front() >= 'A' &&
           text.front() <= 'Z';
}

std::string Lookup::elixir_module(std::string_view text, std::uint32_t enclosing) {
    const auto first = text.substr(0, text.find('.'));
    const auto rest = text.substr(first.size());
    // The last alias of the name before here: a file may hold two modules.
    const auto& imports = facts_.imports;
    const ImportResolution* alias = nullptr;
    for (const auto row : self_.imports_by_name.find(consult(first))) {
        if (imports.range[row].bytes.begin < at_) {
            alias = &self_.imports[row];
        }
    }
    if (alias != nullptr) {
        return alias->original + std::string(rest);
    }
    for (auto scope = enclosing; scope != extract::kNone; scope = facts_.defs.parent[scope]) {
        if (!module_kind(facts_.defs.kind[scope])) {
            continue;
        }
        const auto nested =
            std::string(facts_.str(facts_.defs.qualified_name[scope])) + "." + std::string(first);
        if (const auto sid = ws_.strings.find(nested)) {
            const auto here = [&](const NameEntry& e) {
                return e.ref.file == file_ && module_kind(e.kind);
            };
            if (std::ranges::any_of(ws_.names.by_qname(*sid), here)) {
                return nested + std::string(rest);
            }
        }
    }
    return std::string(text);
}

Outcome Lookup::elixir_named(const std::string& qualified, RefContext context) {
    consult(qualified); // as watch_import does
    consult(std::string_view(qualified).substr(qualified.rfind('.') + 1));
    std::vector<SymRef> found;
    if (const auto sid = ws_.strings.find(qualified)) {
        for (const auto& e : ws_.names.by_qname(*sid)) {
            ++ws_.candidates_examined;
            if (e.family == self_.family && accepts(context, e.kind)) {
                found.push_back(e.ref);
            }
        }
    }
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked; // a module named whole is that module or none here
    }
    return o;
}

} // namespace ulsp::analysis::resolve
