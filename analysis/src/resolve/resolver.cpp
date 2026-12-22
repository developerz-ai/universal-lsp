#include "analysis/resolve/resolver.hpp"

#include "cpp_entities.hpp"
#include "invalidation.hpp"
#include "keyword_args.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "records.hpp"
#include "shifted_facts.hpp"
#include "synthesize.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::analysis::resolve {
namespace {

/// A candidate edge's count as ResolvedEdge holds it. The edge tag's limit
/// (graph::tag), checked where the count is made.
std::uint16_t candidate_count(std::uint32_t count) {
    if (count > 0xffffU) {
        throw core::InvariantError("resolve::Resolver",
                                   std::to_string(count) + " candidates do not fit an edge",
                                   "cap candidates at resolve::kCandidateCap (ADR 0010)");
    }
    return static_cast<std::uint16_t>(count);
}

using extract::kNone;
using graph::EdgeKind;
using graph::Provenance;

core::InvariantError not_live(const char* seam, FileId file) {
    return {seam, "file id " + std::to_string(file) + " is not a live file",
            "use an id from upsert()/find() that has not been removed"};
}

/// What a reference of kind `edge` to `to` is. A C# type is no value: a read
/// of one (`Helper` in `Helper.Assist()`, `Item` in `Item.Limit`) references it.
/// Elsewhere a class may be one (JavaScript, Python), and so is a SQL table.
EdgeKind edge_to(const Workspace& ws, std::string_view language, EdgeKind edge, SymRef to) {
    if (edge != EdgeKind::reads || to.def == kNone || language != "csharp") {
        return edge;
    }
    const auto kind = ws.records[to.file].surface().defs.kind[to.def];
    const bool type = kind == extract::DefKind::class_ || kind == extract::DefKind::interface ||
                      kind == extract::DefKind::type;
    return type ? EdgeKind::references : edge;
}

/// The order edges are kept in.
constexpr auto edge_order = [](const ResolvedEdge& e) {
    return std::tuple{e.from_def, e.to.file, e.to.def, e.kind, e.provenance, e.candidates};
};

} // namespace

Resolver::Resolver(const parse::LanguageRegistry& languages, std::string root)
    : ws_(std::make_unique<Workspace>(languages, std::move(root))) {}

Resolver::~Resolver() = default;

bool Resolver::is_config(std::string_view path) noexcept {
    return ProjectConfig::is_config(path) || CSharpProjects::is_config(path);
}

core::Result<bool> Resolver::set_config(std::string_view path, std::string_view content) {
    all_dirty_ = true;
    return restore_config(path, content);
}

void Resolver::remove_config(std::string_view path) {
    all_dirty_ = true;
    if (CSharpProjects::is_config(path)) {
        ws_->csharp.remove(path);
    } else {
        ws_->config.remove(path);
    }
}

FileId Resolver::upsert(std::string_view path, std::shared_ptr<const FactsSource> facts) {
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
    if (auto& held = ws.records[id];
        held.live && held.source->surface().defs.size() == facts->surface().defs.size() &&
        only_shifted(*held.source->full(), *facts->full())) {
        held.source = std::move(facts); // rows, indexes, edges: all as they were
        held.macro_blocks = rust_macro_blocks(ws.strings, held.surface()); // spans are not
        return id;
    }
    ws.rust.clear();
    const auto before = ws.records[id].live ? surface_of(ws, ws.records[id]) : FileSurface{};
    if (ws.records[id].live) {
        ws.names.remove(ws.strings, id, ws.records[id]);
        ws.cpp_names.remove(ws.strings, id, ws.records[id]);
    }
    auto next = build_record(ws, std::move(facts), path);
    next.consulted = std::move(ws.records[id].consulted);
    next.import_stems = std::move(ws.records[id].import_stems);
    // Until resolve() reads the new ones: a header removed before that still
    // finds who included it through this file (dependents_of_includes).
    next.imports = std::move(ws.records[id].imports);
    ws.records[id] = std::move(next);
    ws.names.add(ws.strings, id, ws.records[id]);
    ws.cpp_names.add(ws.strings, id, ws.records[id]);
    FlatSet<FileId> dirty;
    dependents_of_change(ws, id, before, existed, dirty);
    all_dirty_ = all_dirty_ || (!existed && is_swift_manifest(path)); // targets move
    dirty_.insert(dirty_.end(), dirty.begin(), dirty.end());
    dirty_.push_back(id);
    return id;
}

void Resolver::reserve_for_restore(std::size_t files) {
    ws_->records.reserve(files);
}

FileId Resolver::restore(std::string_view path, std::shared_ptr<const FactsSource> facts,
                         FileResolution resolution) {
    auto& ws = *ws_;
    if (facts == nullptr || ws.files.contains(path) ||
        resolution.imports.size() != facts->surface().imports.size()) {
        throw core::InvariantError(
            "resolve::Resolver::restore",
            "cannot restore '" + std::string(path) + "': " +
                (facts == nullptr ? std::string("no facts")
                 : ws.files.contains(path)
                     ? std::string("already present")
                     : std::to_string(resolution.imports.size()) + " import resolutions for " +
                           std::to_string(facts->surface().imports.size()) + " imports"),
            "restore each file once, with the resolution saved beside its facts");
    }
    const auto id = ws.files.add(path);
    if (ws.records.size() <= id) {
        ws.records.resize(id + 1);
    }
    auto& rec = ws.records[id];
    rec = build_record(ws, std::move(facts), path);
    ws.names.add(ws.strings, id, rec);
    ws.cpp_names.add(ws.strings, id, rec);
    rec.imports = std::move(resolution.imports);
    index_imports(ws, rec);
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
    return CSharpProjects::is_config(path) ? ws_->csharp.set(path, content)
                                           : ws_->config.set(path, content);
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
    ws.rust.clear();
    auto& rec = ws.records[*id];
    FlatSet<FileId> dirty;
    for (const auto& e : entries(rec)) {
        ws.reverse.dependents_of_name(std::get<0>(e), dirty);
        ws.reverse.dependents_of_name(std::get<1>(e), dirty);
    }
    if (rec.reexports || rec.language == "rust") {
        FlatSet<Sid> reexported;
        reexported_names(ws, path, rec.language, rec.surface(), reexported);
        for (const auto name : reexported) {
            ws.reverse.dependents_of_name(name, dirty);
        }
    }
    for (const auto stem : file_stems(path)) {
        ws.reverse.dependents_of_stem(stem, dirty);
    }
    if (!rec.surface().package.empty()) {
        ws.reverse.dependents_of_name(rec.package, dirty);
    }
    for (const auto& [name, ref] : rec.mixins) {
        ws.reverse.dependents_of_name(name, dirty);
    }
    dependents_of_includes(ws, *id, dirty);
    dependents_of_project_usings(ws, rec.surface(), dirty);
    ws.names.remove(ws.strings, *id, rec);
    ws.cpp_names.remove(ws.strings, *id, rec);
    ws.reverse.update(*id, rec.consulted, {});
    ws.reverse.update_stems(*id, rec.import_stems, {});
    ws.files.remove(*id);
    all_dirty_ = all_dirty_ || is_swift_manifest(path);
    rec = FileRecord{};
    dirty.erase(*id);
    dirty_.insert(dirty_.end(), dirty.begin(), dirty.end());
}

void Resolver::move_rows(FileId file, const MovedRows& moved) {
    const auto follow = [&](SymRef& at) {
        if (at.file == file && at.def < moved.to.size()) {
            at.def = moved.to[at.def];
            return at.def != kNone;
        }
        return true;
    };
    for (const auto reader : moved.readers) {
        auto& rec = ws_->records.at(reader);
        // A definition that is gone was cut from the graph: the reader is dirty.
        std::erase_if(rec.edges, [&](ResolvedEdge& e) { return !follow(e.to); });
        std::erase_if(rec.keyword_targets, [&](KeywordTarget& k) { return !follow(k.callee); });
        std::ranges::sort(rec.edges, {}, edge_order);
    }
}

void Resolver::mark_dirty(FileId file) {
    if (live(file)) {
        dirty_.push_back(file);
    }
}

void Resolver::resolve(const EdgeSink& sink) {
    ws_->reexport_targets.clear();
    ws_->export_walks.clear();
    ws_->rust.clear();
    ws_->cpp_units.clear();
    ws_->cpp_functions.clear();
    ws_->cpp_one_std.reset();
    ws_->csharp_answers = {};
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
    // Every file's imports first: a reference can be resolved through another
    // file's scope (a type a callee there declares, Tier 3 member paths), and
    // that lookup must not depend on which file happened to come first.
    std::vector<std::vector<std::string>> stems(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (live(files[i])) {
            stems[i] = resolve_imports(files[i]);
        }
    }
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (live(files[i])) {
            resolve_file(files[i], std::move(stems[i]));
            sink(files[i], ws_->records[files[i]].edges);
        }
    }
    ws_->rust.clear(); // nothing asks between two batches
}

std::vector<std::string> Resolver::resolve_imports(FileId file) {
    auto& ws = *ws_;
    auto& rec = ws.records[file];
    const auto full = rec.source->full();
    const auto& facts = *full;
    const auto path = ws.files.path(file);
    rec.imports.clear();
    index_namespace_import_scopes(rec);
    std::vector<std::string> stems;
    const auto& im = facts.imports;
    for (std::uint32_t i = 0; i < im.size(); ++i) {
        const auto bound =
            rec.language == "python" ? python_members(facts, i) : bound_names(facts, i);
        const auto spec = facts.str(im.spec[i]);
        auto res = rec.language == "csharp"
                       ? (bound.empty() ? detail::resolve_csharp_namespace(ws, rec, i)
                                        : detail::resolve_csharp_alias(ws, rec, i))
                       : resolve_import({.language = rec.language,
                                         .importer = path,
                                         .spec = spec,
                                         .bound = bound,
                                         .angled = std::ranges::binary_search(facts.cpp->angled, i),
                                         .named_stems = &stems},
                                        ws);
        for (auto& s : import_stems(spec)) {
            stems.push_back(std::move(s));
        }
        for (auto& s : entry_stems(rec.language, path, spec, ws.config)) {
            stems.push_back(std::move(s));
        }
        rec.imports.push_back(std::move(res));
    }
    if (const auto subject = subject_base(paths::basename(path))) {
        stems.emplace_back(paths::stem(*subject)); // the subject may appear later
    }
    index_imports(ws, rec);
    std::ranges::sort(stems);
    const auto again = std::ranges::unique(stems);
    stems.erase(again.begin(), again.end());
    return stems;
}

void Resolver::resolve_file(FileId file, std::vector<std::string> stems) {
    auto& ws = *ws_;
    auto& rec = ws.records[file];
    const auto full = rec.source->full();
    const auto& facts = *full;
    ++files_resolved_;

    std::vector<ResolvedEdge> edges;
    edges.reserve(facts.defs.size());
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        edges.push_back({.from_def = facts.defs.parent[d],
                         .to = {file, d},
                         .kind = EdgeKind::contains,
                         .provenance = Provenance::resolved,
                         .candidates = 0});
    }
    FlatSet<Sid> consulted;
    Lookup lookup(ws, file, facts, consulted, stems);
    lookup.elixir_imports(rec.imports);
    lookup.rust_imports(rec.imports);
    for (std::size_t i = 0; i < rec.imports.size(); ++i) {
        auto& imp = rec.imports[i];
        const auto spec = facts.str(facts.imports.spec[i]);
        detail::watch_import(ws, rec.language, spec, imp, consulted);
        for (const auto t : imp.targets) {
            const bool sure = rec.language != "swift" ||
                              swift_same_package(ws.files.path(file), ws.files.path(t), ws.files);
            if (t != file && sure) {
                edges.push_back({.from_def = kNone,
                                 .to = {t, kNone},
                                 .kind = EdgeKind::imports,
                                 .provenance = Provenance::resolved,
                                 .candidates = 0});
            }
        }
    }
    rec.parked = rec.over_cap = rec.external = 0;
    rec.keyword_targets.clear();
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        if (facts.refs.keyword_owner(r) != nullptr) {
            // A label binds a parameter, which is no graph node: no edge.
            if (const auto target = keyword_argument(lookup, r)) {
                rec.keyword_targets.push_back(*target);
            }
            continue;
        }
        // Ruby's `x.level = v` calls `level=`.
        auto kind =
            rec.calls_setter(facts, r) ? EdgeKind::calls : graph::edge_kind(facts.refs.context[r]);
        if (kind == EdgeKind::extends && facts.refs.enclosing[r] == kNone) {
            if (rec.language != "ruby") {
                continue; // an inherit outside any type is Rust's bare `impl Foo`: no base
            }
            kind = EdgeKind::references; // the includer has no name: the file names the module
        }
        if (!kind) {
            continue;
        }
        const auto edge = *kind;
        const auto o = lookup.resolve(r);
        const auto from = facts.refs.enclosing[r];
        switch (o.kind) {
        case Outcome::Kind::resolved:
            edges.push_back({from, o.targets.front(),
                             edge_to(ws, rec.language, edge, o.targets.front()), o.provenance, 0});
            break;
        case Outcome::Kind::candidates: {
            const auto count = candidate_count(o.count);
            for (const auto t : o.targets) {
                edges.push_back({from, t, graph::candidate_of(edge_to(ws, rec.language, edge, t)),
                                 o.provenance, count});
            }
            break;
        }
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
    synthesize_routes(file, facts, lookup, edges);
    cpp_definition_edges(ws, file, consulted, edges);

    std::ranges::sort(edges, {}, edge_order);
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

const extract::FileFacts& Resolver::surface(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::surface", file);
    }
    return ws_->records[file].surface();
}

std::span<const ResolvedEdge> Resolver::edges(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::edges", file);
    }
    return ws_->records[file].edges;
}

std::span<const KeywordTarget> Resolver::keyword_targets(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::keyword_targets", file);
    }
    return ws_->records[file].keyword_targets;
}

} // namespace ulsp::analysis::resolve
