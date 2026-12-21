// Extensions (modifier::receiver): a function written outside a class and called on
// a value of it. Each names its receiver (Defs::receiver), proven where it is
// written, so a class of the same name elsewhere never takes it. A Kotlin class's
// member table holds the ones written on it (receiver_members); a C# value takes the
// extension methods in scope where it is called (csharp_extensions).
#include "lookup.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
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
    std::vector<std::pair<Sid, bool>> buckets; // receiver name, written on an unproven base
    const auto bucket = [&buckets](Sid receiver, bool open) {
        const auto it = std::ranges::find(buckets, receiver, &std::pair<Sid, bool>::first);
        if (it == buckets.end()) {
            buckets.emplace_back(receiver, open);
        } else {
            it->second = it->second || open;
        }
    };
    bool unproven = false;
    for (std::size_t i = 0; i < hierarchy.size(); ++i) {
        const auto& o = rec(hierarchy[i].file);
        bucket(o.def_name[hierarchy[i].def], false);
        Lookup there(ws_, hierarchy[i].file, o.surface(), consulted_, stems_);
        for (const auto r : o.bases.find(hierarchy[i].def)) {
            const auto base = hierarchy.size() < kMost ? there.proven_base(r) : std::nullopt;
            if (!base) {
                unproven = true;
                bucket(consult(o.surface().str(o.surface().refs.name[r])), true);
            } else if (std::ranges::find(hierarchy, *base) == hierarchy.end()) {
                hierarchy.push_back(*base);
            }
        }
    }
    // Each bucket is scanned once and holds an extension once: no two lists share
    // one. Past the cap the rest is unseen, one in scope maybe among it: no answer.
    std::vector<SymRef> proven; // written on a class of the hierarchy
    std::vector<SymRef> maybe;  // written on one no lookup proves: generic, unresolved
    const auto full = [&] { return proven.size() + maybe.size() > kCandidateCap; };
    const auto takes = [&](SymRef e) {
        ++ws_.candidates_examined;
        const auto& r = rec(e.file);
        return r.family == self_.family && accepts(context, r.surface().defs.kind[e.def]);
    };
    for (const auto& [receiver, open] : buckets) {
        const auto it = extensions->by_receiver.find(receiver);
        for (std::size_t k = 0;
             it != extensions->by_receiver.end() && k < it->second.size() && !full(); ++k) {
            const auto e = it->second[k];
            if (!takes(e)) {
                continue;
            }
            Lookup there(ws_, e.file, rec(e.file).surface(), consulted_, stems_);
            const auto written_on = there.extension_receiver(e.def);
            if (written_on && std::ranges::find(hierarchy, *written_on) != hierarchy.end()) {
                proven.push_back(e);
            } else if (!written_on || open) {
                maybe.push_back(e);
            } // else written on another class of that name: never this value's
        }
    }
    for (std::size_t k = 0; k < extensions->any.size() && !full(); ++k) {
        if (takes(extensions->any[k])) {
            maybe.push_back(extensions->any[k]);
        }
    }
    if (full()) {
        Outcome o;
        o.kind = Outcome::Kind::over_cap;
        o.count = static_cast<std::uint32_t>(proven.size() + maybe.size());
        return o;
    }
    std::vector<SymRef> may_apply; // in scope here, or perhaps (a global using)
    std::size_t seen = 0;          // of those, in scope for certain
    for (const auto* group : {&proven, &maybe}) {
        for (const auto e : *group) {
            if (const auto scope = csharp_in_scope(e, enclosing); scope != InScope::no) {
                may_apply.push_back(e);
                seen += scope == InScope::yes ? 1 : 0;
            }
        }
    }
    if (members.found()) {
        // The member when it applies, the extension when it does not (an overload):
        // the arguments decide, unread.
        if (may_apply.empty()) {
            return members;
        }
        auto both = std::move(members.targets);
        both.insert(both.end(), may_apply.begin(), may_apply.end());
        return Outcome::of(std::move(both), Provenance::heuristic);
    }
    if (proven.empty() && maybe.empty()) {
        return members;
    }
    if (proven.size() == 1 && maybe.empty() && !unproven && seen == 1) {
        return Outcome::of(std::move(proven), certain);
    }
    // Not shown to the call by anything read here, or one of several: what it may mean.
    proven.insert(proven.end(), maybe.begin(), maybe.end());
    auto o = Outcome::of(std::move(proven), Provenance::heuristic);
    o.demote();
    return o;
}

Lookup::InScope Lookup::csharp_in_scope(SymRef e, std::uint32_t enclosing) {
    const auto& defs = rec(e.file).surface().defs;
    // Private (a class member's default), protected or private protected in a static
    // class: its class's own, never an extension of a call outside it.
    if (const auto v = defs.visibility[e.def];
        v != extract::Visibility::public_ && v != extract::Visibility::internal &&
        (e.file != file_ || !encloses(facts_, defs.parent[e.def], enclosing))) {
        return InScope::no;
    }
    const auto space = namespace_of(rec(e.file).surface(), e.def);
    if (space.empty()) {
        return InScope::yes; // the global namespace's: in scope everywhere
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
            return InScope::yes;
        }
    }
    // A using the call is under: at the top of the file, or in a namespace around it.
    for (const auto row : self_.wildcard_imports) {
        const auto in = self_.import_scopes[row];
        const auto& imp = self_.imports[row];
        if ((in == extract::kNone || encloses(facts_, in, enclosing)) && !imp.external &&
            imp.original == space) {
            return InScope::yes;
        }
    }
    // A global using holds in its own project's files, and which project a file is
    // of is read nowhere: one in another project proves nothing here.
    return ws_.names.project_using(self_.family, sid) ? InScope::maybe : InScope::no;
}

void Lookup::kotlin_unseen_extension(Outcome& o) {
    if (!o.certain()) {
        return;
    }
    const auto e = o.targets.front();
    const auto& r = rec(e.file);
    const auto& there = r.surface();
    if (r.language != "kotlin" ||
        (there.defs.modifiers[e.def] & extract::modifier::receiver) == 0 ||
        there.defs.parent[e.def] != extract::kNone || e.file == file_ ||
        r.package == self_.package) {
        return; // a member extension, or one of this file's package: seen without an import
    }
    // `import p.name` (not `as` another name), or `import p.*`.
    const auto package = std::string_view(there.package);
    const auto name = there.str(there.defs.name[e.def]);
    const auto& im = facts_.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto spec = facts_.str(im.spec[i]);
        if (im.bound_count[i] == 0) { // `import p.*`
            if (spec.ends_with(".*") && spec.substr(0, spec.size() - 2) == package) {
                return;
            }
            continue;
        }
        const bool names_it = package.empty()
                                  ? spec == name
                                  : spec.size() == package.size() + 1 + name.size() &&
                                        spec.starts_with(package) && spec[package.size()] == '.' &&
                                        spec.ends_with(name);
        for (auto k = im.first_bound[i]; names_it && k < im.first_bound[i] + im.bound_count[i];
             ++k) {
            if (facts_.str(im.bound_names[k]) == name) {
                return;
            }
        }
    }
    o.demote(); // the class's member table alone: no import shows it to this call
}

} // namespace ulsp::analysis::resolve
