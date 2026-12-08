// The method groups of the index backend, one source file each. Each
// registers its handlers on the dispatcher through the Service helpers (tier
// gate, document lane, position boundary) and adds its capabilities.
#ifndef ULSP_ENGINE_SRC_LSP_FEATURES_HPP
#define ULSP_ENGINE_SRC_LSP_FEATURES_HPP

#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/types/infer.hpp"
#include "lsp/service.hpp"

#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

// syntax.cpp: documentSymbol, foldingRange, selectionRange.
void register_syntax(Service& service, rpc::Dispatcher& dispatcher);
void advertise_syntax(rpc::MutDoc& out, rpc::MutVal capabilities);

// semantic_tokens.cpp: semanticTokens/full, /full/delta, /range.
void register_semantic_tokens(Service& service, rpc::Dispatcher& dispatcher);
void advertise_semantic_tokens(rpc::MutDoc& out, rpc::MutVal capabilities);

// navigation_methods.cpp: definition, declaration, typeDefinition,
// implementation, references, documentHighlight.
void register_navigation(Service& service, rpc::Dispatcher& dispatcher);
void advertise_navigation(rpc::MutDoc& out, rpc::MutVal capabilities);

// rename.cpp: prepareRename, rename.
void register_rename(Service& service, rpc::Dispatcher& dispatcher);
void advertise_rename(rpc::MutDoc& out, rpc::MutVal capabilities);

// hierarchy.cpp: workspace/symbol, callHierarchy/*, typeHierarchy/*.
void register_hierarchy(Service& service, rpc::Dispatcher& dispatcher);
void advertise_hierarchy(rpc::MutDoc& out, rpc::MutVal capabilities);

// assist.cpp: hover, signatureHelp, completion.
void register_assist(Service& service, rpc::Dispatcher& dispatcher);
void advertise_assist(rpc::MutDoc& out, rpc::MutVal capabilities);

// types.cpp: inlayHint, and the Tier 3 part of hover.
void register_types(Service& service, rpc::Dispatcher& dispatcher);
void advertise_types(rpc::MutDoc& out, rpc::MutVal capabilities);
/// The document's Tier 3 types; null for a language without type rules.
/// Throws `Cancelled` when `stop` fires.
std::unique_ptr<analysis::types::FileTypes> infer_types(const DocView& view,
                                                        const std::stop_token& stop);
/// A hover section: the type, then the constraints that explain it.
std::string type_section(const analysis::types::TypeAt& at, std::string_view language,
                         bool markdown);

// links.cpp: documentLink, codeLens.
void register_links(Service& service, rpc::Dispatcher& dispatcher);
void advertise_links(rpc::MutDoc& out, rpc::MutVal capabilities);

// extensions.cpp: ulsp/settle, ulsp/impact, ulsp/explore, ulsp/status.
void register_extensions(Service& service, rpc::Dispatcher& dispatcher);
void advertise_extensions(rpc::MutDoc& out, rpc::MutVal capabilities);

/// LSP `SymbolKind` of an extracted definition / an indexed node.
std::int64_t symbol_kind(analysis::extract::DefKind kind) noexcept;
std::int64_t symbol_kind(analysis::graph::NodeKind kind) noexcept;

/// A syntax error of the document's tree: an ERROR node, or a MISSING token.
struct SyntaxError {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::string message;
};

/// ERROR and MISSING nodes, in document order, at most `limit`.
std::vector<SyntaxError> syntax_errors(const DocView& view, std::size_t limit = 200);

/// `params` of `textDocument/publishDiagnostics` for `view`.
rpc::MutVal diagnostics_params(rpc::MutDoc& out, const DocView& view,
                               text::PositionEncoding encoding);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_FEATURES_HPP
