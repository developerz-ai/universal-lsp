#include "lookup.hpp"

#include "analysis/resolve/imports.hpp"
#include "cpp_namespace_lookup.hpp"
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
    const auto homes = paths::zeitwerk_files(constant, ws.files);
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

Lookup::Lookup(Workspace& ws, FileId file, const extract::FileFacts& facts, FlatSet<Sid>& consulted,
               std::vector<std::string>& stems)
    : ws_(ws), file_(file), self_(ws.records[file]), facts_(facts), consulted_(consulted),
      stems_(stems) {}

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
    for (auto p = enclosing; p != extract::kNone; p = facts_.defs.parent[p]) {
        if (p == scope) {
            return true;
        }
    }
    return false;
}

Outcome Lookup::resolve(std::uint32_t ref) {
    const auto& refs = facts_.refs;
    const auto context = refs.context[ref];
    if (context == RefContext::import) {
        return {};
    }
    const auto text = facts_.str(refs.name[ref]);
    const auto receiver = facts_.str(refs.receiver[ref]);
    if (!receiver.empty()) {
        const TypeHint hint{.via = refs.receiver_via[ref],
                            .text = facts_.str(refs.receiver_type[ref])};
        return member(receiver, refs.receiver_is_path[ref] != 0, text, context, refs.enclosing[ref],
                      hint);
    }
    if (auto o = keyword_argument(*this, ref, text)) {
        return *o;
    }

    // C++ specific namespace lookups
    if (self_.language == "cpp" || self_.language == "c") {
        // Check for namespace alias lookup (e.g., fs::f() where fs is an alias)
        const auto& directives = facts_.namespace_directives;

        // Check if this is a qualified reference with a namespace alias
        if (!receiver.empty() && receiver != text) {
            // This could be a qualified call like fs::f()
            Sid name_space_sid = consult(receiver);
            // Check if receiver is a namespace alias
            for (std::size_t i = 0; i < self_.namespace_alias_name.size(); ++i) {
                if (self_.namespace_alias_name[i] == name_space_sid) {
                    if (auto found = cpp_namespace_alias_lookup(self_, facts_, file_, consult(text),
                                                                name_space_sid, ref);
                        found.kind != Outcome::Kind::none) {
                        return found;
                    }
                }
            }
        }

        // Check for using directive lookups (transitive through include graph)
        // If there are using directives in this file, check them
        if (!directives.name.empty()) {
            // For each using directive in this file
            for (std::size_t i = 0; i < directives.name.size(); ++i) {
                std::string_view name_space = facts_.str(directives.name[i]);
                if (auto found = cpp_namespace_alias_lookup(self_, facts_, file_, consult(text),
                                                            consult(name_space), ref);
                    found.kind != Outcome::Kind::none) {
                    return found;
                }
                // Also try inline namespace lookup
                if (auto found =
                        cpp_inline_namespace_lookup(self_, facts_, file_, text, name_space, ref);
                    found.kind != Outcome::Kind::none) {
                    return found;
                }
            }
        }

        // Check for transitive using directives from included files
        // Build include graph and collect using directives from all relevant files
        auto using_directives =
            ulsp::analysis::resolve::collect_using_from_includes(file_, ws_.files, ws_.records);
        for (const auto& using_dir : using_directives) {
            // The using_dir.file is the file that contains the using directive
            // We need to look up in THAT file's record and facts
            const auto& rec = ws_.records[static_cast<std::size_t>(using_dir.file)];
            const auto& rec_facts = rec.surface();
            if (using_dir.namespace_alias) {
                // Handle namespace alias from included file - need to get the target
                for (std::size_t i = 0; i < rec.namespace_alias_name.size(); ++i) {
                    if (rec.namespace_alias_name[i] == using_dir.namespace_alias) {
                        Sid alias_target = rec.namespace_alias_target[i];
                        if (auto found = cpp_namespace_alias_lookup_transitive(
                                rec, rec_facts, using_dir.file, ws_.strings.intern(text),
                                using_dir.namespace_alias, alias_target, ref);
                            found.kind != Outcome::Kind::none) {
                            return found;
                        }
                        // Also check inline namespaces in the target
                        for (std::size_t j = 0; j < rec.inline_namespace_name.size(); ++j) {
                            if (rec.ws->strings.str(rec.inline_namespace_name[j]) ==
                                ws_.strings.str(alias_target)) {
                                Sid inline_ns = rec.inline_namespace_inline_keyword[j];
                                if (auto found = cpp_inline_namespace_lookup_transitive(
                                        rec, rec_facts, using_dir.file, text,
                                        ws_.strings.str(alias_target), ws_.strings.str(inline_ns),
                                        ref);
                                    found.kind != Outcome::Kind::none) {
                                    return found;
                                }
                            }
                        }
                        break;
                    }
                }
            } else {
                // Handle regular using directive: use the included file's record and facts for
                // lookup Use cross-file lookup without range check since the definition is in the
                // included file
                std::string_view name_space = ws_.strings.str(using_dir.spec);
                if (auto found = cpp_namespace_lookup_cross_file(rec, rec_facts, using_dir.file,
                                                                 text, name_space);
                    found.kind != Outcome::Kind::none) {
                    return found;
                }
                // Also try inline namespace lookup
                if (auto found = cpp_inline_namespace_lookup(rec, rec_facts, using_dir.file, text,
                                                             name_space, ref);
                    found.kind != Outcome::Kind::none) {
                    return found;
                }
            }
        }

        // Check for block-scope using in lambdas/nested classes
        if (auto found = cpp_block_using_lookup(self_, facts_, file_, text, text, ref);
            found.kind != Outcome::Kind::none) {
            return found;
        }
    }

    return by_name(text, context, refs.enclosing[ref], ref);
}

Outcome Lookup::by_name(std::string_view text, RefContext context, std::uint32_t enclosing,
                        std::uint32_t /*ref*/) {
    const auto name = consult(text);
    if (auto o = local(name, context, enclosing); o.kind != Outcome::Kind::none) {
        return o;
    }

    // C++ specific: ADL (argument-dependent lookup) for unqualified function calls
    if ((self_.language == "cpp" || self_.language == "c") && context == RefContext::call &&
        enclosing != extract::kNone) {
        // Try to get argument types from the call site
        // For now, we skip ADL as it requires type information from the type engine
        // TODO: Implement ADL when type information is available
    }

    // C++ specific: class-scope using declarations and using-enum
    if ((self_.language == "cpp" || self_.language == "c") && enclosing != extract::kNone) {
        const auto& defs = facts_.defs;
        // Find the enclosing class scope
        std::uint32_t class_scope = extract::kNone;
        for (auto p = enclosing; p != extract::kNone; p = defs.parent[p]) {
            if (defs.kind[p] == extract::DefKind::class_ ||
                defs.kind[p] == extract::DefKind::type) {
                class_scope = p;
                break;
            }
        }

        if (class_scope != extract::kNone) {
            // Check class-scope using declarations
            // Need to get the target name from class_using_target (ws_ has the string store)
            for (std::size_t i = 0; i < self_.class_using_target.size(); ++i) {
                if (self_.class_using_scope[i] == class_scope ||
                    self_.class_using_scope[i] == extract::kNone) {
                    std::string_view target_name = ws_.strings.str(self_.class_using_target[i]);
                    if (auto found = cpp_class_using_lookup(self_, facts_, file_, text, target_name,
                                                            class_scope);
                        found.kind != Outcome::Kind::none) {
                        return found;
                    }
                }
            }

            // Check using-enum
            for (std::size_t i = 0; i < self_.using_enum_name.size(); ++i) {
                if (self_.using_enum_scope[i] == class_scope ||
                    self_.using_enum_scope[i] == extract::kNone) {
                    std::string_view enum_name = ws_.strings.str(self_.using_enum_name[i]);
                    if (auto found = cpp_using_enum_lookup(self_, facts_, file_, text, enum_name,
                                                           class_scope);
                        found.kind != Outcome::Kind::none) {
                        return found;
                    }
                }
            }
        }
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
    if (auto o = imported(name, text, context, enclosing); o.kind != Outcome::Kind::none) {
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
    const auto& defs = facts_.defs;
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
        return accepts(context, r.surface().defs.kind[d]) && !member_kind(r.surface().defs.kind[d]);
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
            for (auto& s :
                 paths::import_stems(r.surface().str(r.surface().imports.spec[k & 0xFFFFFFFFU]))) {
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
        const auto& im = r.surface().imports;
        for (std::uint32_t i = 0; i < im.size() && depth < max_reexport_depth; ++i) {
            if (im.reexport[i] == 0) {
                continue;
            }
            bool named = im.bound_count[i] == 0; // `export * from`: every name
            for (std::uint32_t k = 0; k < im.bound_count[i] && !named; ++k) {
                named = r.surface().str(im.bound_names[im.first_bound[i] + k]) == name;
            }
            if (!named) {
                continue;
            }
            const auto key = (std::uint64_t{f} << 32U) | i;
            auto it = ws_.reexport_targets.find(key);
            if (it == ws_.reexport_targets.end()) {
                ImportRequest req;
                req.language = r.language;
                req.importer = f;
                req.spec = r.surface().str(im.spec[i]);
                auto res = detail::resolve_import(req, ws_);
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
    const auto walk = [&](const auto& self, std::string_view, std::string_view lang,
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
            ImportRequest req2;
            req2.language = lang;
            req2.importer = FileId{0};
            req2.spec = f.str(im.spec[i]);
            const auto res = detail::resolve_import(req2, ws);
            for (const auto t : res.targets) {
                const auto& target = ws.records[t];
                if (!target.live || std::ranges::find(visited, t) != visited.end()) {
                    continue;
                }
                visited.push_back(t);
                target.exports.for_each_name([&](Sid name) { out.insert(name); });
                self(self, ws.files.path(t), target.language, target.surface(), depth + 1);
            }
        }
    };
    walk(walk, importer, language, facts, 0);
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
                if (accepts(context, r.surface().defs.kind[d]) &&
                    !member_kind(r.surface().defs.kind[d])) {
                    found.push_back({f, d});
                }
            }
        }
    }
    return Outcome::of(std::move(found), Provenance::resolved);
}

Outcome Lookup::nested(std::string_view text, RefContext context, std::uint32_t enclosing) {
    const auto& defs = facts_.defs;
    for (auto scope = enclosing; scope != extract::kNone; scope = defs.parent[scope]) {
        if (!class_like(defs.kind[scope])) {
            continue;
        }
        std::string q(facts_.str(defs.qualified_name[scope]));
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

Outcome Lookup::imported(Sid name, std::string_view text, RefContext context,
                         std::uint32_t enclosing) {
    // Imported names from `import X` or `from X import Y` statements.
    // These are stored in the file's imports table and resolved via resolve_import.
    (void)name;
    (void)text;
    (void)context;
    (void)enclosing;
    return {};
}

Outcome Lookup::imported_member(Sid receiver, std::string_view name, RefContext context) {
    // Imported members - members accessed through an imported module/namespace.
    // For example: `mod.member` where `mod` was imported.
    (void)receiver;
    (void)name;
    (void)context;
    return {};
}

Outcome Lookup::global(Sid name, RefContext context, bool member, bool instance_only) {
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
            !in_class(rec(e.ref.file).surface(), e.ref.def)) {
            continue; // C++ `x.f()` / `x->f()` is a member: never a free function
        }
        if (instance_only && rec(e.ref.file).is_static(e.ref.def)) {
            continue;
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

Outcome Lookup::csharp_alias_member(Sid receiver_sid, std::string_view receiver,
                                    std::string_view name, RefContext context,
                                    std::uint32_t enclosing) {
    auto alias = imported(receiver_sid, receiver, RefContext::type, enclosing);
    if (!alias.found()) {
        return alias;
    }
    std::vector<SymRef> found;
    for (const auto owner : alias.targets) {
        auto members = member_of(owner, name, context, 0, true);
        found.insert(found.end(), members.begin(), members.end());
    }
    auto result = Outcome::of(std::move(found), alias.provenance);
    if (result.kind == Outcome::Kind::none) {
        result.kind = Outcome::Kind::parked;
    } else if (alias.kind == Outcome::Kind::candidates && result.certain()) {
        // One surviving member cannot disambiguate the alias's owner.
        result.kind = Outcome::Kind::candidates;
    }
    return result;
}

} // namespace ulsp::analysis::resolve
