#include "lookup.hpp"

#include "paths.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

bool member_kind(DefKind kind) {
    return kind == DefKind::method || kind == DefKind::field;
}

bool class_like(DefKind kind) {
    return kind == DefKind::class_ || kind == DefKind::interface || kind == DefKind::type ||
           kind == DefKind::module;
}

// Several entries for one Ruby constant are a reopened module or class;
// Zeitwerk's file for the constant is its home.
void prefer_zeitwerk(const Workspace& ws, std::string_view constant, std::vector<SymRef>& refs) {
    if (refs.size() < 2) {
        return;
    }
    const auto homes = zeitwerk_files(constant, ws.files);
    std::vector<SymRef> kept;
    for (const auto r : refs) {
        if (std::ranges::find(homes, r.file) != homes.end()) {
            kept.push_back(r);
        }
    }
    if (kept.size() == 1) {
        refs = std::move(kept);
    }
}

} // namespace

Outcome Outcome::of(std::vector<SymRef> targets, Provenance certain) {
    Outcome o;
    std::ranges::sort(targets, {}, [](SymRef r) { return std::pair{r.file, r.def}; });
    const auto dup = std::ranges::unique(targets);
    targets.erase(dup.begin(), dup.end());
    o.count = static_cast<std::uint32_t>(targets.size());
    if (targets.empty()) {
        return o;
    }
    if (targets.size() == 1) {
        o.kind = Kind::resolved;
        o.provenance = certain;
    } else if (targets.size() <= kCandidateCap) {
        o.kind = Kind::candidates;
        o.provenance = Provenance::heuristic;
    } else {
        o.kind = Kind::over_cap;
        targets.clear();
    }
    o.targets = std::move(targets);
    return o;
}

bool accepts(RefContext context, DefKind kind) noexcept {
    switch (context) {
    case RefContext::call:
        return kind == DefKind::function || kind == DefKind::method || kind == DefKind::class_ ||
               kind == DefKind::macro || kind == DefKind::type;
    case RefContext::instantiate:
        return kind == DefKind::class_ || kind == DefKind::type;
    case RefContext::type:
    case RefContext::inherit:
        return class_like(kind);
    case RefContext::decorate:
        return kind == DefKind::function || kind == DefKind::class_;
    case RefContext::write:
        return kind == DefKind::variable || kind == DefKind::field || kind == DefKind::constant;
    case RefContext::read:
        return kind != DefKind::section && kind != DefKind::macro;
    case RefContext::import:
        break;
    }
    return false;
}

Lookup::Lookup(Workspace& ws, FileId file, FlatSet<Sid>& consulted)
    : ws_(ws), file_(file), self_(ws.records[file]), consulted_(consulted) {}

Sid Lookup::consult(std::string_view text) {
    const auto sid = ws_.strings.intern(text);
    consulted_.insert(sid);
    return sid;
}

bool Lookup::visible_from(std::uint32_t scope, std::uint32_t enclosing) const {
    if (scope == extract::kNone) {
        return true;
    }
    for (auto p = enclosing; p != extract::kNone; p = self_.facts().defs.parent[p]) {
        if (p == scope) {
            return true;
        }
    }
    return false;
}

Outcome Lookup::resolve(std::uint32_t ref) {
    const auto& refs = self_.facts().refs;
    const auto context = refs.context[ref];
    if (context == RefContext::import) {
        return {};
    }
    const auto text = self_.facts().str(refs.name[ref]);
    const auto receiver = self_.facts().str(refs.receiver[ref]);
    if (!receiver.empty()) {
        const TypeHint hint{.via = refs.receiver_via[ref],
                            .text = self_.facts().str(refs.receiver_type[ref])};
        return member(receiver, refs.receiver_is_path[ref] != 0, text, context, refs.enclosing[ref],
                      hint);
    }
    return by_name(text, context, refs.enclosing[ref]);
}

Outcome Lookup::by_name(std::string_view text, RefContext context, std::uint32_t enclosing) {
    const auto name = consult(text);
    if (auto o = local(name, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (self_.implicit_self && enclosing != extract::kNone) {
        // `double Circle::area() { return scale(); }`: a bare member of the
        // owner, declared in another file (the header).
        if (const auto owner = owner_of(enclosing); owner && owner->file != file_) {
            if (auto found = member_of(*owner, text, context, 0); !found.empty()) {
                return Outcome::of(std::move(found), Provenance::resolved);
            }
        }
    }
    if (auto o = imported(name, text, context); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (auto o = same_module(name, context); o.kind != Outcome::Kind::none) {
        return o;
    }
    if (auto o = nested(text, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }
    return global(name, context, false);
}

Outcome Lookup::local(Sid name, RefContext context, std::uint32_t enclosing) {
    const auto it = self_.by_name.find(name);
    if (it == self_.by_name.end()) {
        return {};
    }
    const auto& defs = self_.facts().defs;
    int best_depth = -1;
    std::vector<SymRef> best;
    for (const auto d : it->second) {
        const auto kind = defs.kind[d];
        const auto parent = defs.parent[d];
        if (!accepts(context, kind)) {
            continue;
        }
        if (member_kind(kind)) {
            // A method is reached bare only from inside its class, and only
            // where the language has an implicit receiver.
            if (parent == extract::kNone || !self_.implicit_self) {
                continue;
            }
        }
        if (!visible_from(parent, enclosing)) {
            continue;
        }
        int depth = 0;
        for (auto p = parent; p != extract::kNone; p = defs.parent[p]) {
            ++depth;
        }
        if (depth > best_depth) {
            best.clear();
            best_depth = depth;
        }
        if (depth == best_depth) {
            best.push_back({file_, d});
        }
    }
    return Outcome::of(std::move(best), Provenance::resolved);
}

Outcome Lookup::in_exports(std::span<const FileId> files, std::string_view name,
                           RefContext context) {
    const auto sid = consult(name);
    std::vector<SymRef> found;
    for (const auto f : files) {
        const auto& r = rec(f);
        if (!r.live) {
            continue;
        }
        if (const auto it = r.exports.find(sid); it != r.exports.end()) {
            for (const auto d : it->second) {
                ++ws_.candidates_examined;
                if (accepts(context, r.facts().defs.kind[d]) &&
                    !member_kind(r.facts().defs.kind[d])) {
                    found.push_back({f, d});
                }
            }
        }
    }
    return Outcome::of(std::move(found), Provenance::resolved);
}

Outcome Lookup::imported(Sid name, std::string_view text, RefContext context) {
    if (const auto it = self_.imports_by_name.find(name); it != self_.imports_by_name.end()) {
        for (const auto i : it->second) {
            const auto& imp = self_.imports[i];
            if (imp.external) {
                Outcome o;
                o.kind = Outcome::Kind::external;
                return o;
            }
            auto o = in_exports(imp.targets, imp.original.empty() ? text : imp.original, context);
            if (o.kind != Outcome::Kind::none) {
                return o;
            }
        }
        // Bound by an import that names no such definition (a module alias,
        // a missing file): never fall through to an unrelated global name.
        Outcome o;
        o.kind = Outcome::Kind::parked;
        return o;
    }
    std::vector<FileId> wild;
    for (const auto i : self_.wildcard_imports) {
        wild.insert(wild.end(), self_.imports[i].targets.begin(), self_.imports[i].targets.end());
    }
    return wild.empty() ? Outcome{} : in_exports(wild, text, context);
}

Outcome Lookup::same_module(Sid name, RefContext context) {
    // A package is a directory in Go and the JVM languages: its files share
    // one namespace without importing each other.
    const auto& lang = self_.language;
    if (lang != "go" && lang != "java" && lang != "kotlin") {
        return {};
    }
    std::vector<SymRef> found;
    for (const auto f : ws_.files.in_dir(paths::dirname(ws_.files.path(file_)))) {
        const auto& r = rec(f);
        if (f == file_ || !r.live || r.family != self_.family) {
            continue;
        }
        if (const auto it = r.exports.find(name); it != r.exports.end()) {
            for (const auto d : it->second) {
                ++ws_.candidates_examined;
                if (accepts(context, r.facts().defs.kind[d]) &&
                    !member_kind(r.facts().defs.kind[d])) {
                    found.push_back({f, d});
                }
            }
        }
    }
    return Outcome::of(std::move(found), Provenance::resolved);
}

Outcome Lookup::nested(std::string_view text, RefContext context, std::uint32_t enclosing) {
    const auto& defs = self_.facts().defs;
    for (auto scope = enclosing; scope != extract::kNone; scope = defs.parent[scope]) {
        if (!class_like(defs.kind[scope])) {
            continue;
        }
        std::string q(self_.facts().str(defs.qualified_name[scope]));
        q += self_.sep;
        q += text;
        const auto qsid = ws_.strings.find(q);
        if (!qsid) {
            continue;
        }
        std::vector<SymRef> found;
        for (const auto& e : ws_.names.by_qname(*qsid)) {
            ++ws_.candidates_examined;
            if (e.family == self_.family && accepts(context, e.kind)) {
                found.push_back(e.ref);
            }
        }
        if (self_.language == "ruby") {
            prefer_zeitwerk(ws_, q, found);
        }
        if (auto o = Outcome::of(std::move(found), Provenance::resolved);
            o.kind != Outcome::Kind::none) {
            return o;
        }
    }
    return {};
}

Outcome Lookup::global(Sid name, RefContext context, bool member) {
    const auto entries = ws_.names.by_name(name);
    Outcome o;
    if (entries.empty()) {
        o.kind = Outcome::Kind::parked;
        return o;
    }
    // Bounded work per reference whatever the bucket size: a name defined
    // hundreds of times is over the cap before any entry is inspected.
    if (entries.size() > std::size_t{4} * kCandidateCap) {
        o.kind = Outcome::Kind::over_cap;
        o.count = static_cast<std::uint32_t>(entries.size());
        return o;
    }
    std::vector<SymRef> found;
    for (const auto& e : entries) {
        ++ws_.candidates_examined;
        if (e.family != self_.family || !e.global || !accepts(context, e.kind)) {
            continue;
        }
        if (member_kind(e.kind) != member && !(member && e.kind == DefKind::function)) {
            continue; // bare names never land on members; `x.m` lands on members or functions
        }
        found.push_back(e.ref);
    }
    if (self_.language == "ruby") {
        prefer_zeitwerk(ws_, ws_.strings.str(name), found);
    }
    o = Outcome::of(std::move(found), Provenance::name_unique);
    if (o.kind == Outcome::Kind::none) {
        o.kind = Outcome::Kind::parked;
    } else if (member && o.kind == Outcome::Kind::resolved) {
        // A unique name behind an untyped receiver is still a guess.
        o.kind = Outcome::Kind::candidates;
        o.provenance = Provenance::heuristic;
    }
    return o;
}

} // namespace ulsp::analysis::resolve
