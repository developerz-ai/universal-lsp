#include "analysis/resolve/resolver.hpp"

#include "analysis/parse/language_registry.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "synthesize.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;
using graph::EdgeKind;
using graph::Provenance;

const extract::ExtractionRules& rules_of(std::string_view lang) {
    static const extract::ExtractionRules none;
    const auto* language = parse::LanguageRegistry::builtin().find(lang);
    return language == nullptr ? none : language->rules();
}

// What a file's definitions look like to every other file's resolution:
// their Tier 3 type too, which a typed receiver elsewhere may have read.
using Entry = std::tuple<Sid, Sid, extract::DefKind, Sid, bool>;

std::vector<Entry> entries(const FileRecord& r) {
    std::vector<Entry> out;
    for (std::uint32_t d = 0; d < r.def_name.size(); ++d) {
        const bool is_java_static = r.language == "java" && r.is_static(d);
        out.emplace_back(r.def_name[d], r.def_qname[d], r.facts().defs.kind[d], r.def_type[d],
                         is_java_static);
    }
    std::ranges::sort(out);
    return out;
}

FileRecord build_record(Workspace& ws, std::shared_ptr<const extract::FileFacts> facts) {
    FileRecord r;
    r.live = true;
    r.language = facts->language;
    r.family = ws.strings.intern(family(r.language));
    const auto& rules = rules_of(r.language);
    r.sep = rules.qualifier;
    r.implicit_self = rules.receivers.implicit_self;
    r.directory_package = rules.receivers.directory_package;
    r.facts_owner = std::move(facts);
    r.package = ws.strings.intern(r.facts().package);
    const auto& defs = r.facts().defs;
    std::vector<std::pair<Sid, std::uint32_t>> by_name;
    std::vector<std::pair<Sid, std::uint32_t>> exports;
    r.def_name.reserve(defs.size());
    r.def_qname.reserve(defs.size());
    r.def_type.reserve(defs.size());
    by_name.reserve(defs.size());
    for (std::uint32_t d = 0; d < defs.size(); ++d) {
        const auto name = ws.strings.intern(r.facts().str(defs.name[d]));
        r.def_name.push_back(name);
        r.def_qname.push_back(ws.strings.intern(r.facts().str(defs.qualified_name[d])));
        r.def_type.push_back(ws.strings.intern(r.facts().str(defs.type[d])));
        by_name.emplace_back(name, d);
        if (defs.parent[d] == kNone) {
            exports.emplace_back(name, d);
        }
    }
    r.by_name = Index(std::move(by_name));
    r.exports = Index(std::move(exports));
    r.reexports =
        std::ranges::any_of(r.facts().imports.reexport, [](std::uint8_t x) { return x != 0; });
    const auto& b = r.facts().bindings;
    std::vector<std::pair<Sid, std::uint32_t>> bindings;
    bindings.reserve(b.size());
    for (std::uint32_t i = 0; i < b.size(); ++i) {
        bindings.emplace_back(ws.strings.intern(r.facts().str(b.name[i])), i);
    }
    r.bindings = Index(std::move(bindings));
    return r;
}

std::vector<std::string_view> bound_names(const extract::FileFacts& facts, std::uint32_t i) {
    const auto& im = facts.imports;
    std::vector<std::string_view> bound;
    for (std::uint32_t k = 0; k < im.bound_count[i]; ++k) {
        bound.push_back(facts.str(im.bound_names[im.first_bound[i] + k]));
    }
    return bound;
}

ImportResolution csharp_type_alias(Workspace& ws, const FileRecord& importer,
                                   std::string_view spec) {
    ImportResolution out;
    const auto last_dot = spec.rfind('.');
    out.original = last_dot == std::string_view::npos ? spec : spec.substr(last_dot + 1);
    out.declaring_only = true;
    const auto name = ws.strings.intern(out.original);
    for (const auto& entry : ws.names.by_name(name)) {
        if (entry.family == importer.family && entry.global &&
            accepts(extract::RefContext::type, entry.kind) &&
            ws.records[entry.ref.file].declares_import(spec, entry.ref.def) &&
            std::ranges::find(out.targets, entry.ref.file) == out.targets.end()) {
            out.targets.push_back(entry.ref.file);
        }
    }
    out.external = out.targets.empty();
    return out;
}

core::InvariantError not_live(const char* seam, FileId file) {
    return {seam, "file id " + std::to_string(file) + " is not a live file",
            "use an id from upsert()/find() that has not been removed"};
}

} // namespace

Resolver::Resolver(std::string root) : ws_(std::make_unique<Workspace>(std::move(root))) {}

Resolver::~Resolver() = default;

bool Resolver::is_config(std::string_view path) noexcept {
    return ProjectConfig::is_config(path);
}

core::Result<bool> Resolver::set_config(std::string_view path, std::string_view content) {
    all_dirty_ = true;
    return ws_->config.set(path, content);
}

void Resolver::remove_config(std::string_view path) {
    all_dirty_ = true;
    ws_->config.remove(path);
}

FileId Resolver::upsert(std::string_view path, std::shared_ptr<const extract::FileFacts> facts) {
    if (facts == nullptr) {
        throw core::InvariantError("resolve::Resolver::upsert",
                                   "no facts for '" + std::string(path) + "'",
                                   "pass the extracted facts of the file");
    }
    auto& ws = *ws_;
    const bool existed = ws.files.find(path).has_value();
    const auto id = ws.files.add(path);
    if (ws.records.size() <= id) {
        ws.records.resize(id + 1);
    }
    std::vector<Entry> before;
    std::vector<std::string> reexports_before;
    std::shared_ptr<const extract::FileFacts> facts_before;
    std::string language_before;
    if (ws.records[id].live) {
        before = entries(ws.records[id]);
        reexports_before = reexports_of(ws.records[id].facts());
        facts_before = ws.records[id].facts_owner;
        language_before = ws.records[id].language;
        ws.names.remove(id, ws.records[id]);
    }
    auto next = build_record(ws, std::move(facts));
    next.consulted = std::move(ws.records[id].consulted);
    next.import_stems = std::move(ws.records[id].import_stems);
    ws.records[id] = std::move(next);
    ws.names.add(id, ws.records[id]);

    const auto after = entries(ws.records[id]);
    std::vector<Entry> changed;
    std::ranges::set_symmetric_difference(before, after, std::back_inserter(changed));
    FlatSet<FileId> dirty;
    for (const auto& e : changed) {
        ws.reverse.dependents_of_name(std::get<0>(e), dirty);
    }
    const auto& package = ws.records[id].facts().package;
    if (!package.empty() && (!facts_before || facts_before->package != package)) {
        ws.reverse.dependents_of_name(ws.records[id].package, dirty);
    }
    if (facts_before && facts_before->package != package) {
        if (!facts_before->package.empty()) {
            ws.reverse.dependents_of_name(ws.strings.intern(facts_before->package), dirty);
        }
        ws.records[id].by_name.for_each_name(
            [&](Sid name) { ws.reverse.dependents_of_name(name, dirty); });
    }
    if (reexports_of(ws.records[id].facts()) != reexports_before) {
        // Its export surface moved: whoever looked up a name it re-exports,
        // before or now, resolves again.
        FlatSet<Sid> reexported;
        if (facts_before) {
            reexported_names(ws, path, language_before, *facts_before, reexported);
        }
        reexported_names(ws, path, ws.records[id].language, ws.records[id].facts(), reexported);
        for (const auto name : reexported) {
            ws.reverse.dependents_of_name(name, dirty);
        }
    }
    if (!existed) {
        for (const auto stem : file_stems(path)) {
            ws.reverse.dependents_of_stem(stem, dirty);
        }
    }
    dirty_.insert(dirty_.end(), dirty.begin(), dirty.end());
    dirty_.push_back(id);
    return id;
}

void Resolver::index_imports(FileId file) {
    auto& ws = *ws_;
    auto& rec = ws.records[file];
    const auto& facts = rec.facts();
    rec.wildcard_imports.clear();
    std::vector<std::pair<Sid, std::uint32_t>> by_name;
    for (std::uint32_t i = 0; i < rec.imports.size(); ++i) {
        const auto bound = bound_names(facts, i);
        for (const auto b : bound) {
            by_name.emplace_back(ws.strings.intern(b), i);
        }
        const auto& res = rec.imports[i];
        if (bound.empty() && !res.implicit_binding.empty()) {
            by_name.emplace_back(ws.strings.intern(res.implicit_binding), i);
        }
        if (res.wildcard) {
            rec.wildcard_imports.push_back(i);
        }
    }
    rec.imports_by_name = Index(std::move(by_name));
}

FileId Resolver::restore(std::string_view path, std::shared_ptr<const extract::FileFacts> facts,
                         FileResolution resolution) {
    auto& ws = *ws_;
    if (facts == nullptr || ws.files.contains(path) ||
        resolution.imports.size() != facts->imports.size()) {
        throw core::InvariantError(
            "resolve::Resolver::restore",
            "cannot restore '" + std::string(path) + "': " +
                (facts == nullptr ? std::string("no facts")
                 : ws.files.contains(path)
                     ? std::string("already present")
                     : std::to_string(resolution.imports.size()) + " import resolutions for " +
                           std::to_string(facts->imports.size()) + " imports"),
            "restore each file once, with the resolution saved beside its facts");
    }
    const auto id = ws.files.add(path);
    if (ws.records.size() <= id) {
        ws.records.resize(id + 1);
    }
    auto& rec = ws.records[id];
    rec = build_record(ws, std::move(facts));
    ws.names.add(id, rec);
    rec.imports = std::move(resolution.imports);
    index_imports(id);
    rec.import_stems = std::move(resolution.import_stems);
    ws.reverse.update_stems(id, {}, rec.import_stems);
    rec.consulted.reserve(resolution.consulted.size());
    for (const auto& name : resolution.consulted) {
        rec.consulted.push_back(ws.strings.intern(name));
    }
    std::ranges::sort(rec.consulted);
    const auto dup = std::ranges::unique(rec.consulted);
    rec.consulted.erase(dup.begin(), dup.end());
    ws.reverse.update(id, {}, rec.consulted);
    rec.edges = std::move(resolution.edges);
    rec.parked = resolution.parked;
    rec.over_cap = resolution.over_cap;
    rec.external = resolution.external;
    return id;
}

core::Result<bool> Resolver::restore_config(std::string_view path, std::string_view content) {
    return ws_->config.set(path, content);
}

FileResolution Resolver::resolution(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::resolution", file);
    }
    const auto& rec = ws_->records[file];
    FileResolution out;
    out.imports = rec.imports;
    out.edges = rec.edges;
    out.consulted.reserve(rec.consulted.size());
    for (const auto sid : rec.consulted) {
        out.consulted.emplace_back(ws_->strings.str(sid));
    }
    std::ranges::sort(out.consulted);
    out.import_stems = rec.import_stems;
    out.parked = rec.parked;
    out.over_cap = rec.over_cap;
    out.external = rec.external;
    return out;
}

void Resolver::remove(std::string_view path) {
    auto& ws = *ws_;
    const auto id = ws.files.find(path);
    if (!id) {
        throw core::InvariantError("resolve::Resolver::remove",
                                   "'" + std::string(path) + "' was never upserted",
                                   "remove only paths the resolver holds");
    }
    auto& rec = ws.records[*id];
    FlatSet<FileId> dirty;
    for (const auto& e : entries(rec)) {
        ws.reverse.dependents_of_name(std::get<0>(e), dirty);
    }
    if (rec.reexports) {
        FlatSet<Sid> reexported;
        reexported_names(ws, path, rec.language, rec.facts(), reexported);
        for (const auto name : reexported) {
            ws.reverse.dependents_of_name(name, dirty);
        }
    }
    for (const auto stem : file_stems(path)) {
        ws.reverse.dependents_of_stem(stem, dirty);
    }
    if (!rec.facts().package.empty()) {
        ws.reverse.dependents_of_name(rec.package, dirty);
    }
    ws.names.remove(*id, rec);
    ws.reverse.update(*id, rec.consulted, {});
    ws.reverse.update_stems(*id, rec.import_stems, {});
    ws.files.remove(*id);
    rec = FileRecord{};
    dirty.erase(*id);
    dirty_.insert(dirty_.end(), dirty.begin(), dirty.end());
}

void Resolver::mark_dirty(FileId file) {
    if (live(file)) {
        dirty_.push_back(file);
    }
}

void Resolver::resolve(const EdgeSink& sink) {
    ws_->reexport_targets.clear();
    ws_->export_walks.clear();
    if (all_dirty_) {
        all_dirty_ = false;
        for (FileId f = 0; f < file_end(); ++f) {
            dirty_.push_back(f);
        }
    }
    std::ranges::sort(dirty_);
    const auto dup = std::ranges::unique(dirty_);
    dirty_.erase(dup.begin(), dup.end());
    const auto files = std::move(dirty_);
    dirty_.clear();
    for (const auto f : files) {
        if (live(f)) {
            resolve_file(f);
            sink(f, ws_->records[f].edges);
        }
    }
}

void Resolver::resolve_file(FileId file) {
    auto& ws = *ws_;
    auto& rec = ws.records[file];
    const auto& facts = rec.facts();
    const auto path = ws.files.path(file);
    ++files_resolved_;

    // ---- imports
    rec.imports.clear();
    std::vector<std::string> stems;
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto bound = bound_names(facts, i);
        std::uint32_t inline_modules = 0;
        for (std::uint32_t d = 0; rec.language == "rust" && d < facts.defs.size(); ++d) {
            const auto& outer = facts.defs.range[d].bytes;
            const auto& inner = im.range[i].bytes;
            inline_modules += facts.defs.kind[d] == extract::DefKind::module &&
                              outer.begin <= inner.begin && inner.end <= outer.end;
        }
        const auto spec = facts.str(im.spec[i]);
        auto res = rec.language == "csharp" && !bound.empty()
                       ? csharp_type_alias(ws, rec, spec)
                       : resolve_import({.language = rec.language,
                                         .importer = path,
                                         .spec = spec,
                                         .bound = bound,
                                         .inline_modules = inline_modules},
                                        ws);
        for (auto& s : import_stems(spec)) {
            stems.push_back(std::move(s));
        }
        rec.imports.push_back(std::move(res));
    }
    if (const auto subject = subject_base(paths::basename(path))) {
        stems.emplace_back(paths::stem(*subject)); // the subject may appear later
    }
    index_imports(file);

    // ---- edges: structure, imports, references, synthesized
    std::vector<ResolvedEdge> edges;
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        edges.push_back({.from_def = facts.defs.parent[d],
                         .to = {file, d},
                         .kind = EdgeKind::contains,
                         .provenance = Provenance::resolved,
                         .candidates = 0});
    }
    FlatSet<Sid> consulted;
    for (std::size_t i = 0; i < rec.imports.size(); ++i) {
        auto& imp = rec.imports[i];
        const auto spec = facts.str(im.spec[i]);
        if ((rec.language == "kotlin" || rec.language == "java") && imp.wildcard) {
            auto owner = spec.substr(0, spec.size() - 2);
            if (owner.starts_with("static ")) {
                owner.remove_prefix(7);
            } else {
                consulted.insert(ws.strings.intern(owner));
            }
            consulted.insert(ws.strings.intern(owner.substr(owner.rfind('.') + 1)));
        }
        if (imp.declaring_only) {
            const auto declared = ws.strings.intern(imp.original);
            // A declaration added to a candidate invalidates even an import
            // that currently has no matching target.
            consulted.insert(declared);
            std::erase_if(imp.targets, [&](FileId t) {
                const auto& target = ws.records[t];
                return std::ranges::none_of(target.by_name.find(declared), [&](std::uint32_t row) {
                    return (!spec.starts_with("static ") || target.is_static(row)) &&
                           (rec.language != "php" ||
                            accepts(extract::RefContext::type, target.facts().defs.kind[row])) &&
                           target.declares_import(spec, row);
                });
            });
        }
        for (const auto t : imp.targets) {
            if (t != file) {
                edges.push_back({.from_def = kNone,
                                 .to = {t, kNone},
                                 .kind = EdgeKind::imports,
                                 .provenance = Provenance::resolved,
                                 .candidates = 0});
            }
        }
    }
    Lookup lookup(ws, file, consulted, stems);
    rec.parked = rec.over_cap = rec.external = 0;
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto kind = graph::edge_kind(facts.refs.context[r]);
        if (!kind || (*kind == EdgeKind::extends && facts.refs.enclosing[r] == kNone)) {
            continue; // an inherit outside any type is Rust's bare `impl Foo`: no base
        }
        const auto o = lookup.resolve(r);
        const auto from = facts.refs.enclosing[r];
        switch (o.kind) {
        case Outcome::Kind::resolved:
            edges.push_back({from, o.targets.front(), *kind, o.provenance, 0});
            break;
        case Outcome::Kind::candidates:
            for (const auto t : o.targets) {
                edges.push_back({from, t, graph::candidate_of(*kind), o.provenance, o.count});
            }
            break;
        case Outcome::Kind::over_cap:
            ++rec.over_cap;
            break;
        case Outcome::Kind::external:
            ++rec.external;
            break;
        case Outcome::Kind::parked:
        case Outcome::Kind::none:
            ++rec.parked;
            break;
        }
    }
    synthesize_tests(ws, file, lookup, edges);

    auto key = [](const ResolvedEdge& e) {
        return std::tuple{e.from_def, e.to.file, e.to.def, e.kind, e.provenance, e.candidates};
    };
    std::ranges::sort(edges, {}, key);
    const auto dup = std::ranges::unique(edges);
    edges.erase(dup.begin(), dup.end());
    std::vector<Sid> sorted(consulted.begin(), consulted.end());
    std::ranges::sort(sorted);
    ws.reverse.update(file, rec.consulted, sorted);
    rec.consulted = std::move(sorted);
    // Stems of this file's imports and of the re-exports its lookups followed.
    ws.reverse.update_stems(file, rec.import_stems, stems);
    rec.import_stems = std::move(stems);
    rec.edges = std::move(edges);
}

ResolveStats Resolver::stats() const {
    ResolveStats s;
    s.files_resolved = files_resolved_;
    s.candidates_examined = ws_->candidates_examined;
    s.typed_receivers = ws_->typed_receivers;
    for (const auto& r : ws_->records) {
        if (!r.live) {
            continue;
        }
        s.parked += r.parked;
        s.over_cap += r.over_cap;
        s.external += r.external;
        for (const auto& e : r.edges) {
            (graph::is_candidate(e.kind) ? s.candidate_edges : s.certain_edges) += 1;
        }
    }
    return s;
}

std::optional<FileId> Resolver::find(std::string_view path) const {
    return ws_->files.find(path);
}

std::string_view Resolver::path(FileId file) const {
    return ws_->files.path(file);
}

bool Resolver::live(FileId file) const noexcept {
    return ws_->files.live(file);
}

FileId Resolver::file_end() const noexcept {
    return ws_->files.end();
}

const extract::FileFacts& Resolver::facts(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::facts", file);
    }
    return ws_->records[file].facts();
}

std::span<const ResolvedEdge> Resolver::edges(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::edges", file);
    }
    return ws_->records[file].edges;
}

} // namespace ulsp::analysis::resolve
