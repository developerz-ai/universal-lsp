// Elixir names modules whole: `Repo.get` is `Shop.Repo.get` only through
// `alias Shop.Repo`, and `Totals` is `Shop.Orders.Totals` only where that
// module is nested in this file. `String` is never `Shop.Orders.String`.
#include "imports.hpp"
#include "lookup.hpp"
#include "records.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

bool module_kind(DefKind kind) {
    return kind == DefKind::module || kind == DefKind::interface;
}

} // namespace

/// The file-level counterpart of Lookup::elixir_module: the same alias chain
/// on the spec's first segment, read from the importing file's import rows.
std::string expand_import(std::string_view spec, std::string_view importer,
                          std::optional<std::uint32_t> row, const Workspace& ws) {
    std::string whole(spec);
    const auto file = ws.files.find(importer);
    if (file == std::nullopt || !ws.files.live(*file) || *file >= ws.records.size() ||
        !ws.records[*file].live) {
        return whole;
    }
    const auto& facts = *ws.records[*file].source->full();
    const auto& im = facts.imports;
    // Read the directive at its own row, before its lexical scope has ended.
    if (!row || *row >= im.size()) {
        return whole;
    }
    auto at = im.range[*row].bytes.begin;
    for (std::uint32_t pass = 0; pass < 8; ++pass) {
        const auto dot = whole.find('.');
        const auto prefix = std::string_view(whole).substr(0, dot);
        std::uint32_t from = 0;
        std::uint32_t alias = extract::kNone;
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            const auto bound = bound_names(facts, i);
            if (std::ranges::find(bound, prefix) == bound.end()) {
                continue;
            }
            const auto begin = im.range[i].bytes.begin;
            const auto until = im.visible_until[i];
            if (begin >= from && begin < at && (until == extract::kNone || at < until)) {
                from = begin;
                alias = i;
            }
        }
        if (alias == extract::kNone || alias >= ws.records[*file].imports.size() ||
            ws.records[*file].imports[alias].original.empty()) {
            break;
        }
        // `imp.original` is the fully expanded target of an alias row; using
        // it instead of re-parsing the written spec also handles chains of
        // aliases (`alias S.Repo` after `alias Shop, as: S`).
        whole = ws.records[*file].imports[alias].original +
                (dot == std::string::npos ? std::string{} : whole.substr(dot));
        at = im.range[alias].bytes.begin;
    }
    return whole;
}

ImportResolution detail::resolve_elixir(const ImportRequest& r, const Workspace& ws) {
    ImportResolution out;
    out.original = std::string(r.spec);
    const auto expanded = expand_import(r.spec, r.importer, r.row, ws);
    if (const auto sid = ws.strings.find(expanded)) {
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
    const auto& imports = facts_.imports;
    std::uint32_t from = 0;
    std::string whole(first);
    auto alias = extract::kNone;
    for (const auto row : self_.imports_by_name.find(consult(first))) {
        const auto begin = imports.range[row].bytes.begin;
        const auto until = imports.visible_until[row];
        if (begin >= from && begin < at_ && (until == extract::kNone || at_ < until)) {
            from = begin;
            alias = row;
        }
    }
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
