#include "engine/core/allowlist.hpp"

#include <algorithm>
#include <array>

namespace ulsp::core::allowlist {
namespace {

constexpr auto source_files = std::to_array<std::string_view>({
#include "source_files.inc"
});

// Every name ulsp registers: LSP and MCP methods, then MCP tools.
// request-names: begin
constexpr auto requests = std::to_array<std::string_view>({
    "callHierarchy/incomingCalls",
    "callHierarchy/outgoingCalls",
    "exit",
    "initialize",
    "initialized",
    "notifications/initialized",
    "ping",
    "shutdown",
    "textDocument/codeLens",
    "textDocument/completion",
    "textDocument/declaration",
    "textDocument/definition",
    "textDocument/diagnostic",
    "textDocument/didChange",
    "textDocument/didClose",
    "textDocument/didOpen",
    "textDocument/didSave",
    "textDocument/documentHighlight",
    "textDocument/documentLink",
    "textDocument/documentSymbol",
    "textDocument/foldingRange",
    "textDocument/hover",
    "textDocument/implementation",
    "textDocument/inlayHint",
    "textDocument/prepareCallHierarchy",
    "textDocument/prepareRename",
    "textDocument/prepareTypeHierarchy",
    "textDocument/references",
    "textDocument/rename",
    "textDocument/selectionRange",
    "textDocument/semanticTokens/full",
    "textDocument/semanticTokens/full/delta",
    "textDocument/semanticTokens/range",
    "textDocument/signatureHelp",
    "textDocument/typeDefinition",
    "tools/call",
    "tools/list",
    "typeHierarchy/subtypes",
    "typeHierarchy/supertypes",
    "ulsp/explore",
    "ulsp/impact",
    "ulsp/settle",
    "ulsp/status",
    "workspace/didChangeWatchedFiles",
    "workspace/didChangeWorkspaceFolders",
    "workspace/symbol",
    "workspace/willRenameFiles",
    // MCP tools
    "changes_since",
    "edit_symbol",
    "explore",
    "impact",
    "map",
    "path",
    "relations",
    "rename",
    "search",
    "settle",
    "status",
    "structural_search",
    "symbol",
    "trace_to_symbols",
});
// request-names: end

} // namespace

bool source_file(std::string_view path) noexcept {
    return !path.empty() && std::ranges::find(source_files, path) != source_files.end();
}

bool request(std::string_view name) noexcept {
    return !name.empty() && std::ranges::find(requests, name) != requests.end();
}

} // namespace ulsp::core::allowlist
