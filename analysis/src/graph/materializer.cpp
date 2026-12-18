#include "analysis/graph/materializer.hpp"

#include "analysis/extract/symbol_key.hpp"
#include "engine/core/error.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <numeric>
#include <string>

namespace ulsp::analysis::graph {
namespace {

using resolve::FileId;
using resolve::SymRef;

// A file's out-edges are written as one unit: a begin/commit bracket on the sink.
class FileWrite {
public:
    explicit FileWrite(GraphSink& sink) : sink_(sink) { sink_.begin_file(); }

    ~FileWrite() {
        if (!committed_) {
            sink_.abandon_file(); // unwinding: the throw in flight carries the cause
        }
    }

    FileWrite(const FileWrite&) = delete;
    FileWrite& operator=(const FileWrite&) = delete;
    FileWrite(FileWrite&&) = delete;
    FileWrite& operator=(FileWrite&&) = delete;

    void commit() {
        committed_ = true;
        sink_.commit_file();
    }

private:
    GraphSink& sink_;
    bool committed_ = false;
};

} // namespace

std::uint64_t Materializer::EdgeKeyHash::operator()(const EdgeKey& k) const noexcept {
    const std::array<std::uint64_t, 3> words{
        k.from, k.to,
        (std::uint64_t{static_cast<std::uint8_t>(k.kind)} << 40U) |
            (std::uint64_t{static_cast<std::uint8_t>(k.provenance)} << 32U) | k.candidates};
    std::array<char, sizeof(words)> bytes{};
    std::memcpy(bytes.data(), words.data(), sizeof(words));
    return core::hash64(std::string_view(bytes.data(), bytes.size()));
}

void Materializer::drop_incident(GraphId node, FileId current) {
    for (const auto e : sink_.incident_edges(node)) {
        // An edge belongs to the file whose node it leaves (key_of).
        const auto from = owner_.find(sink_.edge(e).from);
        if (from == owner_.end()) {
            throw core::InvariantError("graph::Materializer::drop_incident",
                                       "edge " + std::to_string(e) + " has no owning file",
                                       "every edge is added through sync_edges, from a node "
                                       "of the file that owns it");
        }
        ++stats_.edges_removed;
        if (from->second.file != current) {
            cut_.insert(from->second.file);
        }
    }
}

void Materializer::remove_node(GraphId node, FileId current) {
    drop_incident(node, current);
    sink_.remove_node(node); // cascades the edges just dropped from bookkeeping
    owner_.erase(node);
    ++stats_.nodes_removed;
}

resolve::MovedRows Materializer::sync_nodes(FileId file, std::string_view path,
                                            const extract::FileFacts& facts) {
    if (files_.size() <= file) {
        files_.resize(file + 1);
    }
    FileWrite write(sink_);
    auto& fn = files_[file];
    if (fn.file == 0) {
        fn.file = sink_.add_node(NodeKind::file, Provenance::resolved);
        owner_[fn.file] = {file, extract::kNone};
        ++stats_.nodes_added;
    }
    owners_.replace(file, &facts);
    const auto keys = extract::symbol_keys(path, facts);
    ankerl::unordered_dense::map<core::Hash128, GraphId, KeyHash> before_by_key;
    before_by_key.reserve(fn.keys.size());
    for (std::size_t d = 0; d < fn.keys.size(); ++d) {
        before_by_key.emplace(fn.keys[d], fn.defs[d]);
    }
    ankerl::unordered_dense::set<core::Hash128, KeyHash> taken;
    taken.reserve(keys.size());
    std::vector<core::Hash128> hashes(keys.size());
    std::vector<GraphId> defs(keys.size());
    for (std::uint32_t d = 0; d < keys.size(); ++d) {
        const auto h = keys[d].hash();
        GraphId id = 0;
        if (const auto old = before_by_key.find(h);
            old != before_by_key.end() && old->second != 0) {
            id = old->second;
            before_by_key.erase(old);
            ++stats_.nodes_kept;
        } else {
            id = sink_.add_node(kind_of(facts, d), Provenance::resolved);
            ++stats_.nodes_added;
        }
        if (!taken.insert(h).second) {
            throw core::InvariantError("graph::Materializer::sync_nodes",
                                       "two definitions in '" + std::string(path) +
                                           "' share the key '" + keys[d].canonical() + "'",
                                       "extract assigns ordinals so keys are unique per file");
        }
        owner_[id] = {file, d};
        defs[d] = id;
        hashes[d] = h;
    }
    for (const auto& [key, id] : before_by_key) {
        if (id != 0) {
            remove_node(id, file);
        }
    }
    fn.keys = std::move(hashes);
    const auto before = std::exchange(fn.defs, std::move(defs));
    write.commit();
    return moved_rows(file, before);
}

resolve::MovedRows Materializer::moved_rows(FileId file, std::span<const GraphId> before) const {
    resolve::MovedRows moved;
    FlatSet<FileId> readers;
    for (std::uint32_t d = 0; d < before.size(); ++d) {
        if (before[d] == 0) {
            continue;
        }
        const auto now = owner_.find(before[d]);
        if (now != owner_.end() && now->second.def == d) {
            continue;
        }
        if (moved.to.empty()) {
            moved.to.resize(before.size());
            std::iota(moved.to.begin(), moved.to.end(), 0U);
        }
        if (now == owner_.end()) {
            moved.to[d] = extract::kNone; // remove_node reported its readers
            continue;
        }
        moved.to[d] = now->second.def;
        for (const auto e : sink_.incident_edges(before[d])) {
            const auto reader = owner_.at(sink_.edge(e).from).file;
            if (reader != file) {
                readers.insert(reader);
            }
        }
    }
    moved.readers.assign(readers.begin(), readers.end());
    return moved;
}

NodeKind Materializer::kind_of(const extract::FileFacts& facts, std::uint32_t def) const {
    return owners_.free_function(facts, def) ? NodeKind::function : node_kind(facts.defs.kind[def]);
}

void Materializer::settle_kinds() {
    const auto touched = owners_.take_touched();
    for (const auto ref : touched) {
        const auto old = node(ref);
        const auto want = owners_.free_function(ref) ? NodeKind::function : NodeKind::method;
        if (sink_.node(old).kind == want) {
            continue;
        }
        FileWrite write(sink_);
        auto& fn = files_[ref.file];
        const auto id = sink_.add_node(want, Provenance::resolved);
        ++stats_.nodes_added;
        remove_node(old, ref.file);
        cut_.insert(ref.file);
        fn.defs[ref.def] = id;
        owner_[id] = ref;
        write.commit();
    }
}

bool Materializer::set_definition_visible(SymRef ref, const extract::FileFacts& facts,
                                          bool visible) {
    auto& id = files_.at(ref.file).defs.at(ref.def);
    if ((id != 0) == visible) {
        return false;
    }
    FileWrite write(sink_);
    if (visible) {
        id = sink_.add_node(kind_of(facts, ref.def), Provenance::resolved);
        owner_[id] = ref;
        ++stats_.nodes_added;
    } else {
        remove_node(id, ref.file);
        id = 0;
    }
    cut_.insert(ref.file);
    write.commit();
    return true;
}

void Materializer::remove_file(FileId file) {
    if (file >= files_.size() || files_[file].file == 0) {
        throw core::InvariantError("graph::Materializer::remove_file",
                                   "file id " + std::to_string(file) + " has no nodes",
                                   "remove a file once, after its sync_nodes");
    }
    FileWrite write(sink_);
    auto& fn = files_[file];
    for (const auto id : fn.defs) {
        if (id != 0) {
            remove_node(id, file);
        }
    }
    remove_node(fn.file, file);
    fn = FileNodes{};
    cut_.erase(file);
    owners_.replace(file, nullptr);
    write.commit();
}

Materializer::EdgeKey Materializer::key_of(const FileNodes& fn,
                                           const resolve::ResolvedEdge& e) const {
    return {.from = e.from_def == extract::kNone ? fn.file : fn.defs.at(e.from_def),
            .to = node(e.to),
            .kind = e.kind,
            .provenance = e.provenance,
            .candidates = e.candidates};
}

void Materializer::begin_restore(GraphId node_end) {
    if (!files_.empty()) {
        throw core::InvariantError("graph::Materializer::begin_restore",
                                   "the materializer already holds files",
                                   "restore into a fresh CodeGraph");
    }
    sink_.begin_restore(node_end);
}

void Materializer::restore_nodes(FileId file, std::string_view path,
                                 const extract::FileFacts& facts, GraphId file_node,
                                 std::span<const GraphId> def_nodes) {
    if (files_.size() <= file) {
        files_.resize(file + 1);
    }
    auto& fn = files_[file];
    if (fn.file != 0 || file_node == 0 || def_nodes.size() != facts.defs.size()) {
        throw core::InvariantError("graph::Materializer::restore_nodes",
                                   "cannot restore '" + std::string(path) + "' (file id " +
                                       std::to_string(file) + ", " +
                                       std::to_string(def_nodes.size()) + " nodes for " +
                                       std::to_string(facts.defs.size()) + " definitions)",
                                   "restore each file once, with one node per definition");
    }
    fn.file = file_node;
    owners_.replace(file, &facts);
    restored_.emplace_back(file_node, NodeKind::file);
    owner_[file_node] = {file, extract::kNone};
    const auto keys = extract::symbol_keys(path, facts);
    fn.defs.assign(def_nodes.begin(), def_nodes.end());
    fn.keys.reserve(keys.size());
    for (std::uint32_t d = 0; d < keys.size(); ++d) {
        fn.keys.push_back(keys[d].hash());
        if (def_nodes[d] != 0) {
            restored_.emplace_back(def_nodes[d], node_kind(facts.defs.kind[d]));
            owner_[def_nodes[d]] = {file, d};
        }
    }
}

void Materializer::write_restored_nodes() {
    // Every file is in: each out-of-line definition's owner is known.
    FlatSet<GraphId> methods;
    for (const auto ref : owners_.take_touched()) {
        methods.insert(node(ref));
    }
    for (auto [id, kind] : restored_) {
        if (methods.contains(id) && owners_.free_function(owner_.at(id))) {
            kind = NodeKind::function;
        }
        sink_.restore_node(id, kind);
    }
    restored_ = {};
}

void Materializer::restore_edges(FileId file, std::span<const resolve::ResolvedEdge> edges) {
    write_restored_nodes();
    const auto& fn = files_.at(file);
    ankerl::unordered_dense::set<EdgeKey, EdgeKeyHash> seen;
    std::vector<EdgeEnds> unique;
    unique.reserve(edges.size());
    for (const auto& e : edges) {
        const auto key = key_of(fn, e);
        if (key.from == 0 || key.to == 0) {
            continue;
        }
        if (seen.insert(key).second) {
            unique.push_back({key.from, key.to, key.kind, key.provenance, key.candidates});
        }
    }
    sink_.restore_edges(unique);
}

void Materializer::finish_restore() {
    write_restored_nodes();
    sink_.finish_restore();
}

ankerl::unordered_dense::map<Materializer::EdgeKey, GraphId, Materializer::EdgeKeyHash>
Materializer::owned(const FileNodes& fn) const {
    ankerl::unordered_dense::map<EdgeKey, GraphId, EdgeKeyHash> out;
    const auto add = [&](GraphId node) {
        for (const auto e : sink_.out_edges(node)) {
            const auto ends = sink_.edge(e);
            const EdgeKey key{.from = ends.from,
                              .to = ends.to,
                              .kind = ends.kind,
                              .provenance = ends.provenance,
                              .candidates = ends.candidates};
            if (!out.emplace(key, e).second) {
                throw core::InvariantError("graph::Materializer::owned",
                                           "edges " + std::to_string(out[key]) + " and " +
                                               std::to_string(e) + " are the same edge",
                                           "sync_edges writes each edge of a file once");
            }
        }
    };
    add(fn.file);
    for (const auto d : fn.defs) {
        if (d != 0) {
            add(d);
        }
    }
    return out;
}

void Materializer::sync_edges(FileId file, std::span<const resolve::ResolvedEdge> edges) {
    FileWrite write(sink_);
    const auto& fn = files_.at(file);
    auto old = owned(fn);
    ankerl::unordered_dense::set<EdgeKey, EdgeKeyHash> next;
    for (const auto& e : edges) {
        const EdgeKey key = key_of(fn, e);
        if (key.from == 0 || key.to == 0) {
            continue;
        }
        if (!next.insert(key).second) {
            continue;
        }
        if (const auto kept = old.find(key); kept != old.end()) {
            old.erase(kept);
        } else {
            sink_.add_edge(key.from, key.to, key.kind, key.provenance, key.candidates);
            ++stats_.edges_added;
        }
    }
    for (const auto& [key, id] : old) {
        sink_.remove_edge(id);
        ++stats_.edges_removed;
    }
    write.commit();
}

std::vector<FileId> Materializer::take_cut_owners() {
    std::vector<FileId> out(cut_.begin(), cut_.end());
    cut_.clear();
    return out;
}

GraphId Materializer::node(SymRef ref) const {
    if (ref.file < files_.size() && files_[ref.file].file != 0) {
        const auto& fn = files_[ref.file];
        if (ref.def == extract::kNone) {
            return fn.file;
        }
        if (ref.def < fn.defs.size()) {
            return fn.defs[ref.def];
        }
    }
    throw core::InvariantError("graph::Materializer::node",
                               "no node for file " + std::to_string(ref.file) + " def " +
                                   std::to_string(ref.def),
                               "edges may only target files whose nodes were synced");
}

std::optional<SymRef> Materializer::symbol_of(GraphId node) const {
    if (const auto it = owner_.find(node); it != owner_.end()) {
        return it->second;
    }
    return std::nullopt;
}

} // namespace ulsp::analysis::graph
