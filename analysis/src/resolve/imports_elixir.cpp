// Elixir names modules whole: `Repo.get` is `Shop.Repo.get` only through
// `alias Shop.Repo`, and `Totals` is `Shop.Orders.Totals` only where that
// module is nested in this file. `String` is never `Shop.Orders.String`.
#include "imports.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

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
    // `alias` and a nested `defmodule` both bind the name from where they stand
    // to the end of their block: of those that do, the last one is meant.
    std::uint32_t from = 0;
    std::string whole(first);
    auto alias = extract::kNone;
    const auto before = at_ == 0 ? 0 : at_ - 1;
    self_.scoped_imports.around(consult(first), before, [&](const auto& entry) {
        if (entry.begin >= at_ || (entry.end != extract::kNone && at_ >= entry.end)) {
            return true;
        }
        from = entry.begin;
        alias = entry.row;
        return false;
    });
    if (alias != extract::kNone) {
        // `alias S.Repo` after `alias Shop, as: S`: its own first segment is
        // read where it stands. Each one read stands before the last.
        const auto here = std::exchange(at_, from);
        whole = elixir_module(self_.imports[alias].original, enclosing);
        at_ = here;
    }
    for (auto scope = enclosing; scope != extract::kNone; scope = facts_.defs.parent[scope]) {
        if (!module_kind(facts_.defs.kind[scope])) {
            continue;
        }
        const auto nested =
            std::string(facts_.str(facts_.defs.qualified_name[scope])) + "." + std::string(first);
        if (const auto sid = ws_.strings.find(nested)) {
            for (const auto& e : ws_.names.by_qname(*sid)) {
                if (e.ref.file != file_ || !module_kind(e.kind) ||
                    facts_.defs.parent[e.ref.def] != scope) {
                    continue;
                }
                const auto begin = facts_.defs.range[e.ref.def].bytes.begin;
                if (begin >= from && begin < at_) {
                    from = begin;
                    whole = nested;
                }
            }
        }
    }
    return whole + std::string(rest);
}

void Lookup::elixir_imports(std::vector<ImportResolution>& imports) {
    if (self_.language != "elixir") {
        return;
    }
    const auto here = at_;
    const auto& defs = facts_.defs;
    // Both tables are in document order: one walk knows the modules around each.
    std::vector<std::uint32_t> open;
    std::uint32_t next = 0;
    for (std::uint32_t row = 0; row < imports.size(); ++row) {
        const auto spec = facts_.str(facts_.imports.spec[row]);
        at_ = facts_.imports.range[row].bytes.begin;
        for (; next < defs.size() && defs.range[next].bytes.begin <= at_; ++next) {
            ++ws_.candidates_examined;
            if (module_kind(defs.kind[next])) {
                open.push_back(next);
            }
        }
        while (!open.empty() && defs.range[open.back()].bytes.end <= at_) {
            open.pop_back();
        }
        const auto around = open.empty() ? extract::kNone : open.back();
        const auto whole = elixir_module(spec, around);
        if (whole == spec) {
            continue;
        }
        consult(whole); // as watch_import does
        consult(std::string_view(whole).substr(whole.rfind('.') + 1));
        const auto meant = detail::resolve_elixir(
            {.language = self_.language, .importer = {}, .spec = whole, .bound = {}}, ws_);
        imports[row].targets = meant.targets;
        imports[row].external = meant.external;
    }
    at_ = here;
}

Outcome Lookup::elixir_named(const std::string& qualified, RefContext context) {
    consult(qualified); // as watch_import does
    consult(std::string_view(qualified).substr(qualified.rfind('.') + 1));
    std::vector<SymRef> found;
    if (const auto sid = ws_.strings.find(qualified)) {
        for (const auto& e : ws_.names.by_qname(*sid)) {
            ++ws_.candidates_examined;
            // `defp` is called bare only, in its own module.
            if (e.family == self_.family && accepts(context, e.kind) &&
                rec(e.ref.file).surface().defs.visibility[e.ref.def] !=
                    extract::Visibility::private_) {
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
