// Architecture checks over one snapshot (plan 101 slice 21, F6 and F8):
// declared layer rules (`ulsp.toml [layers.*]`) and their violations, and
// definitions nothing references. Pure; certain edges only where a verdict
// is reported — a guessed edge never fails a CI gate.
#ifndef ULSP_ENGINE_INDEX_ARCHITECTURE_HPP
#define ULSP_ENGINE_INDEX_ARCHITECTURE_HPP

#include "analysis/parse/language_registry.hpp"
#include "engine/index/queries.hpp"
#include "engine/workspace/config.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace ulsp::indexer {

struct LayerViolation {
    std::uint32_t from = 0; // dense node
    std::uint32_t to = 0;
    QueryEdge edge;
    std::string from_layer;
    std::string to_layer;
};

/// Every certain dependency edge from a file of one declared layer to a file
/// of another that the first's `may_use` does not list. Files in no layer
/// are unconstrained. One entry per (from, to) pair, sorted by path and line.
/// `only_file`: the violations starting in that file alone (an editor's open
/// document), without walking the rest of the graph.
std::vector<LayerViolation> layer_violations(const IndexSnapshot& snap,
                                             const workspace::Config& config,
                                             std::optional<std::uint32_t> only_file = {});

struct UnreferencedOptions {
    /// Also report exported / public definitions (a library's API is used
    /// from outside the workspace, so they are skipped by default).
    bool include_exported = false;
    /// Only these files and directories (path_scope.hpp), relative to the root; empty: all.
    std::vector<std::string> paths;
};

/// Definitions with no incoming dependency edge at all — certain or
/// candidate: a candidate means "maybe used" — that are not tests, not in a
/// test or vendored file, not an entrypoint of their language's plugin
/// (`entrypoints.files` / `entrypoints.functions`), not under a decorator that may hand it to
/// a framework (any but `entrypoints.private_decorators`), not an override or
/// implementation (reached by dynamic dispatch), and not a constructor or
/// dunder method. "No static references", never "dead": reflection, string
/// dispatch and callers outside the workspace are invisible here.
/// Rows sorted by path and line.
std::vector<Row> unreferenced(const IndexSnapshot& snap,
                              const analysis::parse::LanguageRegistry& languages,
                              const UnreferencedOptions& options);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_ARCHITECTURE_HPP
