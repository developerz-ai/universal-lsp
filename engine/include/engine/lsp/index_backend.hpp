// The LSP backend over the workspace index (plan 101 slice 15): every method
// past text sync, answered from the open documents (their buffers win over
// the disk) and each workspace folder's published IndexSnapshot.
//
//   L2 syntax     documentSymbol, foldingRange, selectionRange, semanticTokens
//                 (full / delta / range, legend from highlights.scm captures),
//                 publishDiagnostics (ERROR / MISSING nodes, debounced)
//   L3 structure  definition, declaration, typeDefinition, implementation,
//                 references, documentHighlight, prepareRename / rename,
//                 workspace/symbol, callHierarchy/*, typeHierarchy/*
//   L4 semantics  hover, signatureHelp, completion
//   L5 actions    documentLink, codeLens
//   extensions    ulsp/settle, ulsp/impact, ulsp/explore, ulsp/status
//
// A method answers null on a document whose language's tier is below it.
#ifndef ULSP_ENGINE_LSP_INDEX_BACKEND_HPP
#define ULSP_ENGINE_LSP_INDEX_BACKEND_HPP

#include "engine/cache/location.hpp"
#include "engine/core/clock.hpp"
#include "engine/lsp/server.hpp"
#include "engine/watch/watcher.hpp"

#include <chrono>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <memory>
#include <stop_token>
#include <string_view>

namespace ulsp::lsp {

struct IndexBackendOptions {
    const core::Clock* clock = nullptr;
    cache::CacheEnv cache_env;
    /// Null: the platform's native watcher.
    std::function<std::unique_ptr<watch::Watcher>(const std::filesystem::path&)> watcher;
    /// Index extraction workers per folder; 0: core::default_thread_count().
    std::size_t index_threads = 0;
    /// Quiet time after a document's last change before its syntax
    /// diagnostics are published.
    std::chrono::milliseconds diagnostics_delay{150};
    /// Test seam: runs as each request handler starts, on its worker, with
    /// the request's stop token. Null in production.
    std::function<void(std::string_view method, const std::stop_token& stop)> on_request;
};

/// Throws `InvariantError` without a clock.
std::unique_ptr<Backend> make_index_backend(IndexBackendOptions options);

} // namespace ulsp::lsp

#endif // ULSP_ENGINE_LSP_INDEX_BACKEND_HPP
