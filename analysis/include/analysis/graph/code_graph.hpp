// The workspace's code graph: resolver + materializer + graph sink, driven by
// file changes. upsert()/remove() update nodes at once (keys diffed, ids
// kept); settle() re-resolves the dirty files and rewrites only their edges.
//
// Owned by the workspace Strand; not thread-safe.
#ifndef ULSP_ANALYSIS_GRAPH_CODE_GRAPH_HPP
#define ULSP_ANALYSIS_GRAPH_CODE_GRAPH_HPP

#include "analysis/graph/graph_sink.hpp"
#include "analysis/graph/materializer.hpp"
#include "analysis/resolve/resolver.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::graph {

class CodeGraph {
public:
    explicit CodeGraph(std::string root = {}) : resolver_(std::move(root)), materializer_(sink_) {}

    /// Continues a graph a cache loaded: restore() every file, then
    /// restore_edges() every file, before any upsert.
    CodeGraph(std::string root, graph_lite_graph* adopted)
        : sink_(adopted), resolver_(std::move(root)), materializer_(sink_) {}

    core::Result<bool> set_config(std::string_view path, std::string_view content) {
        return resolver_.set_config(path, content);
    }

    void remove_config(std::string_view path) { resolver_.remove_config(path); }

    void upsert(std::string_view path, std::shared_ptr<const extract::FileFacts> facts);

    /// Warm start, in FileId order: the file's facts, its persisted
    /// resolution and the nodes it already has in the adopted graph.
    resolve::FileId restore(std::string_view path, std::shared_ptr<const extract::FileFacts> facts,
                            resolve::FileResolution resolution, GraphId file_node,
                            std::span<const GraphId> def_nodes);

    /// Warm start, once every file is restored: the graph ids of `file`'s
    /// edges (Materializer::edge_ids at save time).
    void restore_edges(resolve::FileId file, std::span<const GraphId> edge_ids) {
        materializer_.restore_edges(file, resolver_.edges(file), edge_ids);
    }

    core::Result<bool> restore_config(std::string_view path, std::string_view content) {
        return resolver_.restore_config(path, content);
    }

    /// Throws InvariantError for a path never upserted.
    void remove(std::string_view path);
    /// Re-resolves the dirty files; returns them (their edges were rewritten).
    std::vector<resolve::FileId> settle();

    const GraphSink& sink() const noexcept { return sink_; }

    const resolve::Resolver& resolver() const noexcept { return resolver_; }

    const Materializer& materializer() const noexcept { return materializer_; }

    /// The node of the first definition named `qualified_name` in `path`.
    std::optional<GraphId> node(std::string_view path, std::string_view qualified_name) const;

    /// Every edge as `from -kind[provenance]-> to`, one per line, sorted; ends
    /// are `path` for files and `path:qualified.name` for definitions. The
    /// golden format of tests/analysis/fixtures/<lang>/resolve.
    std::vector<std::string> dump_edges() const;

private:
    std::string describe(GraphId node) const;

    GraphSink sink_;
    resolve::Resolver resolver_;
    Materializer materializer_;
};

} // namespace ulsp::analysis::graph

#endif // ULSP_ANALYSIS_GRAPH_CODE_GRAPH_HPP
