// Extensions (modifier::receiver): a function written outside a class and called on
// a value of it. Each names its receiver (Defs::receiver), proven where it is
// written, so a class of the same name elsewhere never takes it. A Kotlin class's
// member table holds the ones written on it (receiver_members); a C# value takes the
// extension methods in scope where it is called (csharp_extensions).
#include "lookup.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {

/// The namespace `def` is declared in, as its qualified name; empty: the global one.
std::string_view namespace_of(const extract::FileFacts& facts, std::uint32_t def) {
    for (auto p = facts.defs.parent[def]; p != extract::kNone; p = facts.defs.parent[p]) {
        if (facts.defs.kind[p] == DefKind::module) {
            return facts.str(facts.defs.qualified_name[p]);
        }
    }
    return {};
}

bool encloses(const extract::FileFacts& facts, std::uint32_t outer, std::uint32_t inner) {
    for (auto row = inner; row != extract::kNone; row = facts.defs.parent[row]) {
        if (row == outer) {
            return true;
        }
    }
    return false;
}

void add_once(std::vector<SymRef>& to, SymRef ref) {
    if (std::ranges::find(to, ref) == to.end()) {
        to.push_back(ref);
    }
}

} // namespace

std::optional<SymRef> Lookup::extension_receiver(std::uint32_t def) {
    // `fun Store.shout()`, `this Store s`: Store as this file names it (an import, an
    // alias, its package or namespace), never a class elsewhere called the same.
    const auto spelled = facts_.receiver_of(def);
    if (spelled.empty()) {
        return std::nullopt;
    }
    auto p = Provenance::resolved;
    const auto receiver = type_named(spelled, facts_.defs.parent[def], p);
    return p == Provenance::resolved ? receiver : std::nullopt;
}

std::optional<std::vector<SymRef>> Lookup::receiver_members(SymRef owner, std::string_view name,
                                                            RefContext context) {
    const auto* extensions = ws_.names.extensions(consult(name));
    if (extensions == nullptr) {
        return std::vector<SymRef>{};
    }
    const auto it = extensions->by_receiver.find(rec(owner.file).def_name[owner.def]);
    if (it == extensions->by_receiver.end()) {
        return std::vector<SymRef>{};
    }
    // Each is proven by a lookup in its own file: past the cap, too many to tell.
    if (it->second.size() > kCandidateCap) {
        return std::nullopt;
    }
    std::vector<SymRef> found;
    for (const auto e : it->second) {
        ++ws_.candidates_examined;
        const auto& r = rec(e.file);
        const auto& defs = r.surface().defs;
        // A private one is its file's (or its class's), and a lookup may stand in another
        // file than the call it answers (a callee's type, walked where it is declared):
        // left to the candidates.
        if (r.family != self_.family || !accepts(context, defs.kind[e.def]) ||
            defs.visibility[e.def] == extract::Visibility::private_) {
            continue;
        }
        Lookup there(ws_, e.file, r.surface(), consulted_, stems_);
        if (there.extension_receiver(e.def) == owner) {
            found.push_back(e);
        }
    }
    return found;
}

Outcome Lookup::csharp_extensions(Outcome members, SymRef cls, Provenance certain,
                                  std::string_view name, RefContext context,
                                  std::uint32_t enclosing) {
    const auto* extensions = ws_.names.extensions(consult(name));
    if (extensions == nullptr) {
        return members;
    }
    // The class and its bases, proven. A base not proven may be the receiver of any
    // extension written on its name: those may be meant, none is certain.
    constexpr std::size_t kMost = 16; // a hierarchy, not a cycle in broken source
    std::vector<SymRef> hierarchy{cls};
    std::vector<Sid> unproven;
    for (std::size_t i = 0; i < hierarchy.size(); ++i) {
        const auto& o = rec(hierarchy[i].file);
        Lookup there(ws_, hierarchy[i].file, o.surface(), consulted_, stems_);
        for (const auto r : o.bases.find(hierarchy[i].def)) {
            const auto base = hierarchy.size() < kMost ? there.proven_base(r) : std::nullopt;
            if (!base) {
                unproven.push_back(consult(o.surface().str(o.surface().refs.name[r])));
            } else if (std::ranges::find(hierarchy, *base) == hierarchy.end()) {
                hierarchy.push_back(*base);
            }
        }
    }
    std::vector<SymRef> proven; // written on a class of the hierarchy
    std::vector<SymRef> maybe;  // written on one no lookup proves: generic, unresolved
    const auto takes = [&](SymRef e) {
        ++ws_.candidates_examined;
        const auto& r = rec(e.file);
        return r.family == self_.family && accepts(context, r.surface().defs.kind[e.def]);
    };
    for (const auto& h : hierarchy) {
        const auto bucket = extensions->by_receiver.find(rec(h.file).def_name[h.def]);
        if (bucket == extensions->by_receiver.end()) {
            continue;
        }
        for (const auto e : bucket->second) {
            if (!takes(e) || proven.size() + maybe.size() > kCandidateCap) {
                continue;
            }
            Lookup there(ws_, e.file, rec(e.file).surface(), consulted_, stems_);
            const auto receiver = there.extension_receiver(e.def);
            if (!receiver) {
                add_once(maybe, e);
            } else if (std::ranges::find(hierarchy, *receiver) != hierarchy.end()) {
                add_once(proven, e);
            } // else written on another class of that name: never this value's
        }
    }
    for (const auto base : unproven) {
        if (const auto bucket = extensions->by_receiver.find(base);
            bucket != extensions->by_receiver.end()) {
            for (const auto e : bucket->second) {
                if (takes(e) && std::ranges::find(proven, e) == proven.end()) {
                    add_once(maybe, e);
                }
            }
        }
    }
    for (const auto e : extensions->any) {
        if (takes(e)) {
            add_once(maybe, e);
        }
    }
    std::vector<SymRef> in_scope;
    for (const auto* group : {&proven, &maybe}) {
        for (const auto e : *group) {
            if (csharp_in_scope(e, enclosing)) {
                in_scope.push_back(e);
            }
        }
    }
    if (members.found()) {
        // The member when it applies, the extension when it does not (an overload):
        // the arguments decide, unread.
        if (in_scope.empty()) {
            return members;
        }
        auto both = std::move(members.targets);
        for (const auto e : in_scope) {
            add_once(both, e);
        }
        return Outcome::of(std::move(both), Provenance::heuristic);
    }
    if (proven.empty() && maybe.empty()) {
        return members;
    }
    if (proven.size() == 1 && maybe.empty() && unproven.empty() && in_scope.size() == 1) {
        return Outcome::of(std::move(proven), certain);
    }
    // Not shown to the call by anything read here, or one of several: what it may mean.
    proven.insert(proven.end(), maybe.begin(), maybe.end());
    auto o = Outcome::of(std::move(proven), Provenance::heuristic);
    o.demote();
    return o;
}

bool Lookup::csharp_in_scope(SymRef e, std::uint32_t enclosing) {
    const auto space = namespace_of(rec(e.file).surface(), e.def);
    if (space.empty()) {
        return true; // the global namespace's: in scope everywhere
    }
    // Recorded: a global using of it, added or removed anywhere, re-resolves this.
    const auto sid = consult(space);
    // A namespace around the call, or one inside it (`namespace Ext.Inner` sees Ext's).
    for (auto p = enclosing; p != extract::kNone; p = facts_.defs.parent[p]) {
        if (facts_.defs.kind[p] != DefKind::module) {
            continue;
        }
        const auto around = facts_.str(facts_.defs.qualified_name[p]);
        if (around == space || (around.starts_with(space) && around[space.size()] == '.')) {
            return true;
        }
    }
    // A using the call is under: at the top of the file, or in a namespace around it.
    for (const auto row : self_.wildcard_imports) {
        const auto in = self_.import_scopes[row];
        const auto& imp = self_.imports[row];
        if ((in == extract::kNone || encloses(facts_, in, enclosing)) && !imp.external &&
            imp.original == space) {
            return true;
        }
    }
    return ws_.names.project_using(self_.family, sid);
}

} // namespace ulsp::analysis::resolve
