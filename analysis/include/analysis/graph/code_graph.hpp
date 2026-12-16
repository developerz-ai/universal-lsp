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

namespace ulsp::analysis::parse {
class LanguageRegistry;
}

namespace ulsp::analysis::graph {

class CodeGraph {
public:
    explicit CodeGraph(std::string root = {}) : resolver_(std::move(root)), materializer_(sink_) {}

    core::Result<bool> set_config(std::string_view path, std::string_view content) {
        return resolver_.set_config(path, content);
    }

    void remove_config(std::string_view path) { resolver_.remove_config(path); }

    /// Install the registry used for language rules. Default-constructed graphs
    /// keep the builtin registry until this is called.
    void set_language_registry(const parse::LanguageRegistry* registry) {
        resolver_.set_language_registry(registry);
    }

    void upsert(std::string_view path, std::shared_ptr<const resolve::FactsSource> facts);

    /// Warm start, before anything else: the graph is rebuilt from what a
    /// cache saved — begin_restore, restore() every file in FileId order,
    /// restore_edges() every file, finish_restore — then upserts go on as usual.
    /// `node_end`: what sink().node_end() was when the cache was saved.
    void begin_restore(GraphId node_end, std::size_t files) {
        resolver_.reserve_for_restore(files);
        materializer_.begin_restore(node_end);
    }

    /// The file's facts, its persisted resolution and the node ids it had.
    resolve::FileId restore(std::string_view path,
                            std::shared_ptr<const resolve::FactsSource> facts,
                            resolve::FileResolution resolution, GraphId file_node,
                            std::span<const GraphId> def_nodes);

    /// Once every file is restored: `file`'s resolved edges.
    void restore_edges(resolve::FileId file) {
        materializer_.restore_edges(file, resolver_.edges(file));
    }

    void finish_restore() { materializer_.finish_restore(); }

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
