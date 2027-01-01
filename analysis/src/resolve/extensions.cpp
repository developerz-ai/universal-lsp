// Extensions (modifier::receiver): a function written outside a class and called on
// a value of it. Each names its receiver (Defs::receiver), proven where it is
// written, so a class of the same name elsewhere never takes it. A Kotlin class's
// member table holds the ones written on it (receiver_members); a C# value takes the
// extension methods in scope where it is called (csharp_extensions).
#include "analysis/extract/csharp_type_identity.hpp"
#include "imports.hpp"
#include "kotlin_lookup.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "package_paths.hpp"

#include <algorithm>
#include <iterator>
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
    if (const auto dot = spelled.rfind('.');
        dot != std::string_view::npos && self_.language == "kotlin") { // `Outer.Tok`
        return PackagePaths(*this).base(spelled.substr(0, dot), spelled.substr(dot + 1),
                                        facts_.defs.parent[def]);
    }
    auto p = Provenance::resolved;
    const auto receiver = type_named(spelled, facts_.defs.parent[def], p);
    return p == Provenance::resolved ? receiver : std::nullopt;
}

std::optional<std::vector<SymRef>> Lookup::receiver_members(SymRef owner, std::string_view name,
                                                            RefContext context) {
    const auto* extensions = ws_.names.extensions(self_.family, consult(name), ws_.records);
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
        // A private one is its file's, or its class's, which the lookup does not tell. In Kotlin
        // any of a class is seen where an object of it is around, or an import names it.
        const bool of_class = defs.parent[e.def] != extract::kNone;
        if (of_class && r.language == "kotlin") {
            continue;
        }
        if (r.family != self_.family || !accepts(context, defs.kind[e.def]) ||
            (of_class && defs.visibility[e.def] == extract::Visibility::private_) ||
            !kotlin_sees(ws_, ws_.speaker, e)) {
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
    const auto* extensions = ws_.names.extensions(self_.family, consult(name), ws_.records);
    if (extensions == nullptr) {
        return members;
    }
    // The class and its bases, proven. A base not proven may be the receiver of any
    // extension written on its name: those may be meant, none is certain.
    // A hierarchy of kMost classes, not a cycle in broken source; past kRead base
    // references read (a class of hundreds of interfaces) the receivers are not all
    // known: no answer.
    constexpr std::size_t kMost = 16;
    constexpr std::size_t kRead = 4 * kMost;
    const auto too_many = [] {
        Outcome o;
        o.kind = Outcome::Kind::over_cap;
        return o;
    };
    std::vector<SymRef> hierarchy{cls};
    std::vector<std::pair<Sid, bool>> buckets; // receiver name, written on an unproven base
    FlatMap<Sid, std::size_t> bucket_at;       // receiver name -> its row in buckets
    const auto bucket = [&](Sid receiver, bool open) {
        const auto [it, added] = bucket_at.try_emplace(receiver, buckets.size());
        if (added) {
            buckets.emplace_back(receiver, open);
        } else {
            buckets[it->second].second = buckets[it->second].second || open;
        }
    };
    bool unproven = false;
    std::size_t read = 0;
    for (std::size_t i = 0; i < hierarchy.size(); ++i) {
        const auto& o = rec(hierarchy[i].file);
        bucket(o.def_name[hierarchy[i].def], false);
        const auto bases = o.bases.find(hierarchy[i].def);
        if (bases.size() > kRead - read) {
            return too_many();
        }
        read += bases.size();
        Lookup there(ws_, hierarchy[i].file, o.surface(), consulted_, stems_);
        for (const auto r : bases) {
            const auto base = hierarchy.size() < kMost ? there.proven_base(r) : std::nullopt;
            if (!base) {
                unproven = true;
                bucket(consult(o.base(r).name), true);
            } else if (std::ranges::find(hierarchy, *base) == hierarchy.end()) {
                hierarchy.push_back(*base);
            }
        }
    }
    // Each bucket is scanned once and holds an extension once: no two lists share
    // one. One budget bounds the entries examined, those written on another class of
    // the name included: of more no answer, for one in scope may be among the rest. All
    // are asked or none, for who comes first among them the files decide.
    constexpr std::size_t kBudget = std::size_t{4} * (kCandidateCap + 1);
    std::size_t reachable = extensions->any.size();
    for (const auto& [receiver, open] : buckets) {
        if (const auto it = extensions->by_receiver.find(receiver);
            it != extensions->by_receiver.end()) {
            reachable += it->second.size();
        }
    }
    if (reachable > kBudget) {
        return too_many();
    }
    std::vector<SymRef> proven; // written on a class of the hierarchy
    std::vector<SymRef> maybe;  // written on one no lookup proves: generic, unresolved
    const auto takes = [&](SymRef e) {
        ++ws_.candidates_examined;
        const auto& r = rec(e.file);
        const auto& defs = r.surface().defs;
        const bool of_another_file = // `file static class Ext`
            e.file != file_ && defs.visibility[e.def] == extract::Visibility::file;
        return r.family == self_.family && accepts(context, defs.kind[e.def]) && !of_another_file &&
               Overloads(*this).takes(e) != Tri::no;
    };
    for (const auto& [receiver, open] : buckets) {
        const auto it = extensions->by_receiver.find(receiver);
        for (std::size_t k = 0; it != extensions->by_receiver.end() && k < it->second.size(); ++k) {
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
    std::ranges::copy_if(extensions->any, std::back_inserter(maybe), takes);
    if (proven.size() + maybe.size() > kCandidateCap) {
        auto o = too_many();
        o.count = static_cast<std::uint32_t>(proven.size() + maybe.size());
        return o;
    }
    std::vector<SymRef> may_apply; // in scope here, or perhaps (a global using)
    std::size_t seen = 0;          // of those, in scope for certain
    for (const auto* group : {&proven, &maybe}) {
        for (const auto e : *group) {
            if (const auto scope = csharp_in_scope(e, enclosing); scope != Reach::no) {
                may_apply.push_back(e);
                seen += scope == Reach::yes ? 1 : 0;
            }
        }
    }
    if (members.found() && !Overloads(*this).refuses(members)) {
        // The member when it applies, the extension when it does not (an overload): both
        // take as many arguments, and their types decide, unread.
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

Lookup::Reach Lookup::csharp_in_scope(SymRef e, std::uint32_t enclosing) {
    const auto& defs = rec(e.file).surface().defs;
    // Private (a class member's default), protected or private protected in a static
    // class: its class's own, never an extension of a call outside it.
    const auto v = defs.visibility[e.def];
    const bool of_file = v == extract::Visibility::file; // `file static class`: the file's own
    if (v != extract::Visibility::public_ && v != extract::Visibility::internal &&
        (e.file != file_ || !(of_file || encloses(facts_, defs.parent[e.def], enclosing)))) {
        return Reach::no;
    }
    // In scope by its namespace's name, and seen: declared in an assembly the call's
    // compilation has (csharp_projects.hpp).
    const auto named = csharp_named(namespace_of(rec(e.file).surface(), e.def), enclosing);
    if (named == Tri::no) {
        return Reach::no;
    }
    switch (tri_min(named, csharp_sees(e))) {
    case Tri::yes:
        return Reach::yes;
    case Tri::maybe:
        return Reach::maybe;
    case Tri::no:
        break;
    }
    return Reach::no;
}

Outcome Lookup::csharp_project_type(Sid name, RefContext context, std::uint32_t enclosing,
                                    std::string_view identity) {
    const auto entries = ws_.names.by_name(name);
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        Outcome o;
        o.kind = Outcome::Kind::over_cap;
        o.count = static_cast<std::uint32_t>(entries.size());
        return o;
    }
    std::vector<SymRef> found;
    bool sure = true;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        if (e.family != self_.family || !e.global || !accepts(context, e.kind) ||
            (!identity.empty() && !extract::names_type(e.kind))) {
            continue;
        }
        const auto& there = rec(e.ref.file).surface();
        const auto parent = there.defs.parent[e.ref.def];
        if (!identity.empty() &&
            (there.defs.csharp_identity.empty() ||
             extract::csharp_leaf(there.str(there.defs.csharp_identity[e.ref.def])) != identity)) {
            continue;
        }
        if (ws_.file_local(e) || is_member(there, e.ref.def) || parent == extract::kNone ||
            there.defs.kind[parent] != DefKind::module) {
            continue; // a using of a namespace shows none of what a type in it holds
        }
        // One with no modifier is its assembly's: csharp_sees knows.
        const auto named = csharp_named(namespace_of(there, e.ref.def), enclosing);
        if (const auto seen = named == Tri::no ? named : tri_min(named, csharp_sees(e.ref));
            seen != Tri::no) {
            found.push_back(e.ref);
            sure = sure && seen == Tri::yes;
        }
    }
    auto o = Outcome::of(std::move(found), Provenance::resolved);
    if (!sure) {
        o.demote();
    }
    return o;
}

Tri Lookup::csharp_named(std::string_view space, std::uint32_t enclosing) {
    if (space.empty()) {
        return Tri::yes; // the global namespace's: in scope everywhere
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
            return Tri::yes;
        }
    }
    // A using the call is under: at the top of the file, or in a namespace around it.
    for (const auto row : self_.wildcard_imports) {
        const auto in = self_.import_scopes[row];
        const auto& imp = self_.imports[row];
        if ((in == extract::kNone || encloses(facts_, in, enclosing)) && !imp.external &&
            imp.original == space) {
            return Tri::yes;
        }
    }
    // A global using holds in the files of its own project (csharp_projects.hpp): a
    // source file's, a project file's `<Using>`, the SDK's implicit ones. The same for
    // every call of the file: asked once per batch.
    const auto key = (std::uint64_t{file_} << 32U) | sid;
    if (const auto it = ws_.csharp_answers.scope.find(key); it != ws_.csharp_answers.scope.end()) {
        return it->second;
    }
    const auto holding = ws_.names.project_usings(self_.family, sid);
    std::vector<std::string_view> holders;
    holders.reserve(holding.size());
    for (const auto f : holding) {
        holders.push_back(ws_.files.path(f));
    }
    ws_.candidates_examined += holders.size();
    const auto r = ws_.csharp.scope(ws_.files.path(file_), space, holders);
    ws_.csharp_answers.scope.emplace(key, r);
    return r;
}

Tri Lookup::csharp_sees(SymRef e) {
    if (detail::csharp_kin(ws_, file_, e.file) == CSharpProjects::Kin::none) {
        return Tri::no;
    }
    const auto& defs = rec(e.file).surface().defs;
    // Another assembly sees it only when it and every type around it are public.
    bool own_assembly = defs.visibility[e.def] != extract::Visibility::public_;
    for (auto p = defs.parent[e.def]; p != extract::kNone && !own_assembly; p = defs.parent[p]) {
        own_assembly =
            defs.kind[p] != DefKind::module && defs.visibility[p] != extract::Visibility::public_;
    }
    auto& cache = own_assembly ? ws_.csharp_answers.sees_internal : ws_.csharp_answers.sees;
    const auto key = (std::uint64_t{file_} << 32U) | e.file;
    if (const auto it = cache.find(key); it != cache.end()) {
        return it->second;
    }
    const auto r = ws_.csharp.visible(ws_.files.path(file_), ws_.files.path(e.file), own_assembly);
    cache.emplace(key, r);
    return r;
}

} // namespace ulsp::analysis::resolve
