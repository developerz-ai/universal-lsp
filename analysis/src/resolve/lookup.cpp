#include "lookup.hpp"

#include "cpp_namespace_lookup.hpp"
#include "imports.hpp"
#include "keyword_args.hpp"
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

bool in_class(const extract::FileFacts& facts, std::uint32_t def) {
    const auto parent = facts.defs.parent[def];
    return parent != extract::kNone && class_like(facts.defs.kind[parent]) &&
           facts.defs.kind[parent] != DefKind::module;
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

Lookup::Lookup(Workspace& ws, FileId file, FlatSet<Sid>& consulted, std::vector<std::string>& stems)
    : ws_(ws), file_(file), self_(ws.records[file]), consulted_(consulted), stems_(stems) {}

std::vector<std::string> reexports_of(const extract::FileFacts& facts) {
    std::vector<std::string> out;
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        if (im.reexport[i] == 0) {
            continue;
        }
        std::string line(facts.str(im.spec[i]));
        for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
            line += '\x1f';
            line += facts.str(im.bound_names[im.first_bound[i] + k]);
        }
        out.push_back(std::move(line));
    }
    return out;
}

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
    if (context == RefContext::read) {
        if (auto o = keyword_argument(*this, ref, text)) {
            return *o;
        }
    }
    const auto& directives = self_.facts().namespace_directives;
    if (std::ranges::binary_search(directives.signature_types, ref)) {
        const auto name_space = self_.facts().str(directives.name.front());
        if (auto found =
                cpp_namespace_lookup(self_, file_, consult(text), consult(name_space), ref);
            found.kind != Outcome::Kind::none) {
            return found;
        }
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
    const auto rows = self_.by_name.find(name);
    if (rows.empty()) {
        return {};
    }
    const auto& defs = self_.facts().defs;
    int best_depth = -1;
    std::vector<SymRef> best;
    for (const auto d : rows) {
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
    auto usable = [&](const FileRecord& r, std::uint32_t d) {
        ++ws_.candidates_examined;
        return accepts(context, r.facts().defs.kind[d]) && !member_kind(r.facts().defs.kind[d]);
    };
    std::vector<SymRef> found;
    bool barrel = false;
    for (const auto f : files) {
        const auto& r = rec(f);
        if (!r.live) {
            continue;
        }
        if (const auto rows = r.exports.find(sid); !rows.empty()) {
            for (const auto d : rows) {
                if (usable(r, d)) {
                    found.push_back({f, d});
                }
            }
        } else {
            barrel = barrel || r.reexports;
        }
    }
    if (!barrel) {
        return Outcome::of(std::move(found), Provenance::resolved);
    }
    // A barrel (`export * from`): the walk is shared by every lookup of this
    // batch; the stems of what it followed are replayed into this file's.
    auto key = std::pair{std::vector<FileId>(files.begin(), files.end()), sid};
    auto it = ws_.export_walks.find(key);
    if (it == ws_.export_walks.end()) {
        Workspace::ExportWalk walk;
        std::vector<FileId> visited;
        walk_exports(files, sid, name, 0, visited, walk);
        it = ws_.export_walks.emplace(std::move(key), std::move(walk)).first;
    }
    const auto& walk = it->second;
    for (const auto k : walk.missing) {
        if (stemmed_.insert(k).second) {
            const auto& r = rec(static_cast<FileId>(k >> 32U));
            for (auto& s : import_stems(r.facts().str(r.facts().imports.spec[k & 0xFFFFFFFFU]))) {
                stems_.push_back(std::move(s));
            }
        }
    }
    found.clear();
    for (const auto ref : walk.defs) {
        if (usable(rec(ref.file), ref.def)) {
            found.push_back(ref);
        }
    }
    return Outcome::of(std::move(found), Provenance::resolved);
}

void Lookup::walk_exports(std::span<const FileId> files, Sid sid, std::string_view name,
                          std::uint32_t depth, std::vector<FileId>& visited,
                          Workspace::ExportWalk& out) {
    // A chain of barrels deeper than this is a cycle the visited set missed
    // or a pathological tree: past it the name stays unresolved, never guessed.
    constexpr std::uint32_t max_reexport_depth = 8;
    for (const auto f : files) {
        if (std::ranges::find(visited, f) != visited.end()) {
            continue;
        }
        visited.push_back(f);
        const auto& r = rec(f);
        if (!r.live) {
            continue;
        }
        if (const auto rows = r.exports.find(sid); !rows.empty()) {
            for (const auto d : rows) {
                out.defs.push_back({f, d});
            }
            continue; // its own definition shadows anything it re-exports
        }
        const auto& im = r.facts().imports;
        for (std::uint32_t i = 0; i < im.size() && depth < max_reexport_depth; ++i) {
            if (im.reexport[i] == 0) {
                continue;
            }
            bool named = im.bound_count[i] == 0; // `export * from`: every name
            for (std::uint32_t k = 0; k < im.bound_count[i] && !named; ++k) {
                named = r.facts().str(im.bound_names[im.first_bound[i] + k]) == name;
            }
            if (!named) {
                continue;
            }
            const auto key = (std::uint64_t{f} << 32U) | i;
            auto it = ws_.reexport_targets.find(key);
            if (it == ws_.reexport_targets.end()) {
                auto res = resolve_import({.language = r.language,
                                           .importer = ws_.files.path(f),
                                           .spec = r.facts().str(im.spec[i]),
                                           .bound = {}},
                                          ws_.files, ws_.config);
                it = ws_.reexport_targets.emplace(key, std::move(res.targets)).first;
            }
            if (it->second.empty()) {
                out.missing.push_back(key);
            }
            const std::vector<FileId> targets = it->second; // the recursion may rehash the map
            walk_exports(targets, sid, name, depth + 1, visited, out);
        }
    }
}

void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out) {
    constexpr std::uint32_t max_reexport_depth = 8;
    std::vector<FileId> visited;
    const auto walk = [&](const auto& self, std::string_view path, std::string_view lang,
                          const extract::FileFacts& f, std::uint32_t depth) -> void {
        const auto& im = f.imports;
        for (std::uint32_t i = 0; i < im.size(); ++i) {
            if (im.reexport[i] == 0) {
                continue;
            }
            for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
                out.insert(ws.strings.intern(f.str(im.bound_names[im.first_bound[i] + k])));
            }
            if (im.bound_count[i] != 0 || depth == max_reexport_depth) {
                continue;
            }
            const auto res = resolve_import(
                {.language = lang, .importer = path, .spec = f.str(im.spec[i]), .bound = {}},
                ws.files, ws.config);
            for (const auto t : res.targets) {
                const auto& target = ws.records[t];
                if (!target.live || std::ranges::find(visited, t) != visited.end()) {
                    continue;
                }
                visited.push_back(t);
                target.exports.for_each_name([&](Sid name) { out.insert(name); });
                self(self, ws.files.path(t), target.language, target.facts(), depth + 1);
            }
        }
    };
    walk(walk, importer, language, facts, 0);
}

Outcome Lookup::imported(Sid name, std::string_view text, RefContext context) {
    if (const auto rows = self_.imports_by_name.find(name); !rows.empty()) {
        for (const auto i : rows) {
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
    if (!self_.directory_package) {
        return {};
    }
    std::vector<SymRef> found;
    for (const auto f : ws_.files.in_dir(paths::dirname(ws_.files.path(file_)))) {
        const auto& r = rec(f);
        if (f == file_ || !r.live || r.family != self_.family) {
            continue;
        }
        if (const auto rows = r.exports.find(name); !rows.empty()) {
            for (const auto d : rows) {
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
            if (e.family == self_.family && reachable(e) && accepts(context, e.kind)) {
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
        if (e.family != self_.family || !e.global || !reachable(e) || !accepts(context, e.kind)) {
            continue;
        }
        if (member_kind(e.kind) != member && !(member && e.kind == DefKind::function)) {
            continue; // bare names never land on members; `x.m` lands on members or functions
        }
        if (member && self_.members_only && e.kind == DefKind::function &&
            !in_class(rec(e.ref.file).facts(), e.ref.def)) {
            continue; // C++ `x.f()` / `x->f()` is a member: never a free function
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
