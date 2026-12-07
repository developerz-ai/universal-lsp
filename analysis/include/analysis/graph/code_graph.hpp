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

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::graph {

class CodeGraph {
public:
    explicit CodeGraph(std::string root = {}) : resolver_(std::move(root)), materializer_(sink_) {}

    core::Result<bool> set_config(std::string_view path, std::string_view content) {
        return resolver_.set_config(path, content);
    }

    void remove_config(std::string_view path) { resolver_.remove_config(path); }

    void upsert(std::string_view path, extract::FileFacts facts);
    /// Throws InvariantError for a path never upserted.
    void remove(std::string_view path);
    void settle();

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
