// Elixir names modules whole: `Repo.get` is `Shop.Repo.get` only through
// `alias Shop.Repo`, and `Totals` is `Shop.Orders.Totals` only where that
// module is nested in this file. `String` is never `Shop.Orders.String`.
#include "closed_sets.hpp"
#include "counted_calls.hpp"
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

constexpr std::string_view kOwnModule = "__MODULE__";

/// What `__MODULE__` is in `enclosing`; empty in no module, and in a macro, whose `quote` has
/// that of the module it is used in.
std::string own_module(const extract::FileFacts& facts, std::uint32_t enclosing) {
    const auto& defs = facts.defs;
    for (auto def = enclosing; def != extract::kNone; def = defs.parent[def]) {
        if (defs.kind[def] == DefKind::macro) {
            return {};
        }
    }
    auto def = enclosing;
    // Of what a module holds, its name says which: a `defimpl` is no definition.
    while (def != extract::kNone && !module_kind(defs.kind[def]) &&
           defs.parent[def] != extract::kNone && !module_kind(defs.kind[defs.parent[def]])) {
        def = defs.parent[def];
    }
    if (def == extract::kNone) {
        return {};
    }
    auto module = facts.str(defs.qualified_name[def]);
    if (!module_kind(defs.kind[def])) {
        const auto own = facts.str(defs.name[def]).size() + 1;
        module.remove_suffix(std::min(own, module.size()));
    }
    return std::string(module);
}

} // namespace

ImportResolution detail::resolve_elixir(const ImportRequest& r, Workspace& ws) {
    ImportResolution out;
    out.original = std::string(r.spec);
    if (const auto sid = ws.strings.find(r.spec)) {
        for (const auto& e : ws.names.by_qname(*sid)) {
            ws.candidates_examined.step();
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
    return self_.language == "elixir" && !text.empty() &&
           ((text.front() >= 'A' && text.front() <= 'Z') ||
            text.substr(0, text.find('.')) == kOwnModule);
}

std::string Lookup::elixir_module(std::string_view text, std::uint32_t enclosing, int depth) {
    constexpr int max_depth = 32; // an alias of an alias of an alias
    constexpr std::string_view root = "Elixir.";
    if (text.starts_with(root)) { // means that module, whatever its first word is bound to
        return std::string(text.substr(root.size()));
    }
    const auto first = text.substr(0, text.find('.'));
    const auto rest = text.substr(first.size());
    if (first == kOwnModule) {
        return own_module(facts_, enclosing) + std::string(rest);
    }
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
    if (alias != extract::kNone && depth < max_depth) {
        // `alias S.Repo` after `alias Shop, as: S`: its own first segment is
        // read where it stands. Each one read stands before the last.
        const auto here = std::exchange(at_, from);
        whole = elixir_module(self_.imports[alias].original, extract::definition_at(facts_, from),
                              depth + 1);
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

Outcome Lookup::elixir_field(std::string_view of, std::string_view name, std::uint32_t enclosing) {
    // As a write, which lands on no function: `u.name` is not `def name(u)`.
    if (!elixir_module_name(of)) {
        return global(consult(name), RefContext::write, true, false, enclosing);
    }
    auto o =
        elixir_named(elixir_module(of, enclosing) + "." + std::string(name), RefContext::write);
    std::erase_if(o.targets, [&](SymRef r) { // `@name 1` of the module
        return rec(r.file).surface().defs.kind[r.def] != DefKind::field;
    });
    return o.targets.empty() ? Outcome::park()
                             : Outcome::of(std::move(o.targets), Provenance::resolved);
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
    if (context == RefContext::call) {
        move_miscounted(ws_, found, passed_, miscounted_);
    }
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    ClosedSets(*this).of_module(o);
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked; // a module named whole is that module or none here
    }
    return o;
}

Outcome Lookup::elixir_attribute(Sid name, std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    const auto module_of = [&](std::uint32_t def) {
        while (def != extract::kNone && !module_kind(defs.kind[def])) {
            def = defs.parent[def]; // one set in a macro's `quote` too
        }
        return def;
    };
    const auto around = module_of(enclosing);
    auto last = extract::kNone;
    for (const auto row : self_.by_name.find(name)) {
        ++ws_.candidates_examined;
        if (defs.kind[row] == DefKind::constant && module_of(row) == around &&
            defs.range[row].bytes.begin < at_) {
            last = row; // in document order
        }
    }
    return last == extract::kNone ? Outcome{} : Outcome::of({{file_, last}}, Provenance::resolved);
}

} // namespace ulsp::analysis::resolve
