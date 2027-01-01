#include "analysis/resolve/resolver.hpp"

#include "invalidation.hpp"
#include "keyword_args.hpp"
#include "lookup.hpp"
#include "paths.hpp"
#include "python_exports.hpp"
#include "records.hpp"
#include "shifted_facts.hpp"
#include "synthesize.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

core::InvariantError not_live(const char* seam, FileId file) {
    return {seam, "file id " + std::to_string(file) + " is not a live file",
            "use an id from upsert()/find() that has not been removed"};
}

} // namespace

Resolver::Resolver(const parse::LanguageRegistry& languages, std::string root)
    : ws_(std::make_unique<Workspace>(languages, std::move(root))) {}

Resolver::~Resolver() = default;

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
    ws.join(id); // what it was goes from every table
    const auto& held = ws.records[id];
    // Then no lookup has another answer, and what resolving told is kept. The record is built
    // anew all the same: it holds places, and rows of the surface, which numbers the bases
    // alone in a file restored from the cache and every reference in one just extracted.
    const bool shifted = held.live &&
                         held.source->surface().defs.size() == facts->surface().defs.size() &&
                         only_shifted(*held.source->full(), *facts->full());
    ws.rust.clear();
    read_autoload_settings(id, &facts->surface());
    const auto before = held.live && !shifted ? surface_of(ws, held) : FileSurface{};
    const auto family = ws.strings.intern(ws.languages.family(facts->surface().language));
    const bool mixed = ws.names.mixed(family);
    if (held.live) {
        ws.names.remove(id, held);
        ws.cpp_names.remove(ws.strings, id, held);
        ws.member_writes.remove(id, held);
    }
    auto next = build_record(ws, std::move(facts), path);
    // Of a file that changed, until resolve() tells anew: a header removed before that still
    // finds who included it through this file (dependents_of_includes).
    static_cast<Resolved&>(next) = std::move(static_cast<Resolved&>(ws.records[id]));
    ws.records[id] = std::move(next);
    ws.names.add(id, ws.records[id]);
    ws.cpp_names.add(ws.strings, id, ws.records[id]);
    ws.member_writes.add(id, ws.records[id]);
    ws.rust.moves(id, !ws.records[id].rust_moved.empty());
    // With the first file of a second language each name may have another spelling.
    all_dirty_ = all_dirty_ || (!mixed && ws.names.mixed(family));
    if (shifted) {
        if (auto& record = ws.records[id];
            record.imports.size() == record.surface().imports.size()) { // else still to resolve
            index_imports(ws, record);
        }
        return id;
    }
    FlatSet<FileId> dirty;
    if (anybody_asked()) {
        dependents_of_change(ws, id, before, dirty);
    }
    ws.edited.add(id);
    if (is_swift_manifest(path)) { // targets move
        const bool moved = ws.files.declare(paths::dirname(path),
                                            swift_declared_targets(ws.records[id].surface(), path));
        all_dirty_ = all_dirty_ || moved || !existed;
    }
    if (!existed) {
        check_autoload_marker(path);
        ws.cargo.files_changed();
        came_or_went_.emplace_back(path);
    }
    dirty_.insert(dirty_.end(), dirty.begin(), dirty.end());
    dirty_.push_back(id);
    return id;
}

void Resolver::attach(std::shared_ptr<const Saved> saved) {
    if (saved == nullptr) {
        throw core::InvariantError("resolve::Resolver::attach", "nothing saved",
                                   "attach the workspace a cache holds, or upsert its files");
    }
    ws_->attach(std::move(saved));
}

bool Resolver::as_saved(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::as_saved", file);
    }
    if (ws_->saved == nullptr || file >= ws_->saved->files()) {
        return false;
    }
    const auto* record = ws_->records.known(file);
    return record == nullptr || !record->anew;
}

FileResolution Resolver::resolution(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::resolution", file);
    }
    const auto& rec = ws_->records[file];
    FileResolution out;
    out.imports = rec.imports;
    out.edges = rec.edges.edges();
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
    ws.join(*id);
    auto& rec = ws.records[*id];
    FlatSet<FileId> dirty;
    dependents_of_definitions(ws, *id, dirty);
    if (rec.reexports || rec.language == "rust") {
        FlatSet<Sid> reexported;
        reexported_names(ws, path, rec.language, rec.surface(), reexported);
        for (const auto name : reexported) {
            ws.reverse.dependents_of_name(name, dirty);
        }
    }
    if (!rec.surface().package.empty()) {
        ws.reverse.dependents_of_name(rec.package, dirty);
    }
    if (rec.file_class) {
        ws.reverse.dependents_of_name(*rec.file_class, dirty);
    }
    for (const auto* names : {&rec.mixins, &rec.mixed_into}) {
        for (const auto& [name, ref] : *names) {
            ws.reverse.dependents_of_name(name, dirty);
        }
    }
    if (rec.language == "python") {
        if (const auto name = ws.strings.find(runs_of(path))) {
            ws.reverse.dependents_of_name(*name, dirty);
        }
    }
    dependents_of_includes(ws, *id, dirty);
    dependents_of_project_usings(ws, rec.surface(), dirty);
    ws.names.remove(*id, rec);
    ws.cpp_names.remove(ws.strings, *id, rec);
    ws.member_writes.remove(*id, rec);
    ws.rust.moves(*id, false);
    ws.reverse.update(*id, rec.consulted, {});
    ws.reverse.update_stems(*id, rec.import_stems, {});
    came_or_went_.emplace_back(path); // before it goes: `path` may be the file set's own
    ws.files.remove(*id);
    forget_labels(ws, *id);
    ws.labelled.erase(*id);
    ws.names.reads.drop(*id);
    ws.cargo.files_changed();
    all_dirty_ = all_dirty_ || is_swift_manifest(came_or_went_.back());
    read_autoload_settings(*id, nullptr);
    check_autoload_marker(came_or_went_.back());
    rec = FileRecord{};
    dirty.erase(*id);
    dirty_.insert(dirty_.end(), dirty.begin(), dirty.end());
}

void Resolver::move_rows(FileId file, MovedRows moved) {
    if (!moved.readers.empty() || (!moved.to.empty() && ws_->labelled.contains(file))) {
        moved_.emplace_back(file, std::move(moved));
    }
}

void Resolver::follow_moves(std::span<const FileId> dirty) {
    FlatMap<FileId, std::vector<std::uint32_t>> rows; // before the first move of the file -> now
    FlatSet<FileId> readers;
    FlatSet<FileId> labelled;
    const auto add = [&](const auto& files, FlatSet<FileId>& out) {
        for (const auto reader : files) {
            if (live(reader) && !std::ranges::binary_search(dirty, reader)) {
                out.insert(reader);
            }
        }
    };
    for (auto& [file, moved] : std::exchange(moved_, {})) {
        add(moved.readers, readers);
        if (const auto at = ws_->labelled.find(file); at != ws_->labelled.end()) {
            add(at->second, labelled);
        }
        if (const auto [at, first] = rows.try_emplace(file, moved.to); !first) {
            for (auto& row : at->second) {
                row = row < moved.to.size() ? moved.to[row] : row;
            }
        }
    }
    const auto follow = [&](SymRef& at) {
        const auto now = rows.find(at.file);
        if (now != rows.end() && at.def < now->second.size()) {
            at.def = now->second[at.def];
            return at.def != extract::kNone;
        }
        return true;
    };
    for (const auto reader : labelled) {
        std::erase_if(ws_->records[reader].keyword_targets,
                      [&](KeywordTarget& k) { return !follow(k.callee); });
    }
    for (const auto reader : readers) {
        auto& rec = ws_->records[reader];
        // A definition that is gone was cut from the graph: its readers are dirty.
        auto edges = rec.edges.edges();
        std::erase_if(edges, [&](ResolvedEdge& e) { return !follow(e.to); });
        for (ProvenRef& row : rec.proven_refs) {
            row.to = follow(row.to) ? row.to : SymRef{};
        }
        std::ranges::sort(edges, {}, edge_order);
        rec.edges = PackedEdges(edges);
        rec.anew = true;
    }
}

void Resolver::mark_dirty(FileId file) {
    if (live(file)) {
        dirty_.push_back(file);
    }
}

void Resolver::resolve(const EdgeSink& sink, std::chrono::milliseconds per_file) {
    cut_short_.clear();
    ws_->clear_answers();
    FlatSet<FileId> dirty;
    dependents_of_paths(*ws_, std::exchange(came_or_went_, {}), dirty);
    ws_->edited.clear();
    if (anybody_asked()) {
        dependents_of_circles(*ws_, dirty);
    }
    ws_->python_ran.clear();
    dirty_.insert(dirty_.end(), dirty.begin(), dirty.end());
    if (std::exchange(autoload_moved_, false)) {
        mark_autoloading_dirty();
    }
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
    follow_moves(files);
    // Every file's imports first: a reference can be resolved through another
    // file's scope (a type a callee there declares, Tier 3 member paths), and
    // that lookup must not depend on which file happened to come first.
    std::vector<std::vector<std::string>> stems(files.size());
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (live(files[i])) {
            stems[i] = resolve_imports(files[i], per_file);
        }
    }
    const auto half_read = std::exchange(cut_short_, {}); // resolve_file() notes them again
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (live(files[i])) {
            const bool spent = std::ranges::binary_search(half_read, files[i]);
            resolve_file(files[i], std::move(stems[i]),
                         spent ? std::chrono::milliseconds{0} : per_file);
            sink(files[i], ws_->records[files[i]].edges.edges());
        }
    }
    ws_->rust.clear(); // nothing asks between two batches
}

std::vector<std::string> Resolver::resolve_imports(FileId file, std::chrono::milliseconds limit) {
    auto& ws = *ws_;
    auto& rec = ws.records[file];
    const auto& facts = rec.surface();
    const auto path = ws.files.path(file);
    rec.imports.clear();
    std::vector<std::string> stems;
    const TableReads::For noted(ws.names.reads, file);
    try {
        const parse::TimeLimit time(limit);
        for (std::uint32_t i = 0; i < facts.imports.size(); ++i) {
            ws.candidates_examined.step();
            const auto spec = facts.str(facts.imports.spec[i]);
            auto res = resolve_statement(ws, rec, path, i, &stems);
            for (auto& s : import_stems(spec)) {
                stems.push_back(std::move(s));
            }
            for (auto& s : entry_stems(rec.language, path, spec, ws)) {
                stems.push_back(std::move(s));
            }
            rec.imports.push_back(std::move(res));
        }
    } catch (const core::Cancelled&) { // parse::TimeLimit
        cut_short_.push_back(file);
        rec.imports.resize(facts.imports.size()); // unknown: no target, and not external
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

bool Resolver::anybody_asked() const noexcept {
    return files_resolved_ != 0 || ws_->saved != nullptr;
}

ResolveStats Resolver::stats() const {
    ResolveStats s;
    s.files_resolved = files_resolved_;
    s.candidates_examined = ws_->candidates_examined.value();
    s.typed_receivers = ws_->typed_receivers;
    for (FileId file = 0; file < file_end(); ++file) {
        const auto& r = ws_->records[file];
        if (!r.live) {
            continue;
        }
        s.parked += r.parked;
        s.over_cap += r.over_cap;
        s.external += r.external;
        for (const auto& e : r.edges.edges()) {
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

std::vector<ResolvedEdge> Resolver::edges(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::edges", file);
    }
    return ws_->records[file].edges.edges();
}

std::span<const KeywordTarget> Resolver::keyword_targets(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::keyword_targets", file);
    }
    return ws_->records[file].keyword_targets;
}

std::span<const ProvenRef> Resolver::proven_refs(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::proven_refs", file);
    }
    return ws_->records[file].proven_refs;
}

std::span<const std::uint32_t> Resolver::trusted_refs(FileId file) const {
    if (!live(file)) {
        throw not_live("resolve::Resolver::trusted_refs", file);
    }
    return ws_->records[file].trusted_refs;
}

} // namespace ulsp::analysis::resolve
