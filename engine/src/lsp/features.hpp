// The method groups of the index backend, one source file each. Each
// registers its handlers on the dispatcher through the Service helpers (tier
// gate, document lane, position boundary) and adds its capabilities.
#ifndef ULSP_ENGINE_SRC_LSP_FEATURES_HPP
#define ULSP_ENGINE_SRC_LSP_FEATURES_HPP

#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/types/infer.hpp"
#include "engine/index/index_snapshot.hpp"
#include "lsp/service.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

// syntax.cpp: documentSymbol, foldingRange, selectionRange.
void register_syntax(Service& service, rpc::Dispatcher& dispatcher);
void advertise_syntax(rpc::MutDoc& out, rpc::MutVal capabilities);
/// A grammar's keyword tokens: anonymous nodes spelled as lower-case words, sorted.
const std::vector<std::string>& grammar_keywords(const analysis::parse::Language& language);

/// The keyword tokens a grammar accepts at one place.
struct KeywordFilter {
    const std::vector<std::string>* tokens = nullptr; // grammar_keywords
    std::set<std::string_view> accepted;              // names the grammar owns

    /// False only for a token of the grammar that is not accepted here: a
    /// keyword the grammar has no token for (a plugin's `self`) is not its to judge.
    bool offers(std::string_view keyword) const;
};

/// The tokens `language` accepts after the last token ending at or before
/// `begin` (bytes): the lookahead set of that token's next parse state.
/// nullopt wherever the tree cannot say — no token there, the cursor inside
/// one, a token with no next state, a token no node shows may come next, or
/// a token on an earlier line with error recovery between it and the word at
/// `begin` — and the caller offers every keyword.
std::optional<KeywordFilter> keywords_accepted_at(const analysis::parse::Language& language,
                                                  TSNode root, std::string_view text,
                                                  std::uint32_t begin);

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

// file_renames.cpp: workspace/willRenameFiles.
void register_file_renames(Service& service, rpc::Dispatcher& dispatcher);
void advertise_file_renames(const Service& service, rpc::MutDoc& out, rpc::MutVal capabilities);

// hierarchy.cpp: workspace/symbol, callHierarchy/*, typeHierarchy/*.
void register_hierarchy(Service& service, rpc::Dispatcher& dispatcher);
void advertise_hierarchy(rpc::MutDoc& out, rpc::MutVal capabilities);

// assist.cpp: hover, signatureHelp.
void register_assist(Service& service, rpc::Dispatcher& dispatcher);
void advertise_assist(rpc::MutDoc& out, rpc::MutVal capabilities);

// completion.cpp: completion.
void register_completion(Service& service, rpc::Dispatcher& dispatcher);
void advertise_completion(rpc::MutDoc& out, rpc::MutVal capabilities);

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

// kinds.cpp
/// LSP `SymbolKind` of an extracted definition / an indexed node.
std::int64_t symbol_kind(analysis::extract::DefKind kind) noexcept;
std::int64_t symbol_kind(analysis::graph::NodeKind kind) noexcept;
/// LSP `CompletionItemKind` of the same.
std::int64_t completion_kind(analysis::extract::DefKind kind) noexcept;
std::int64_t completion_kind(analysis::graph::NodeKind kind) noexcept;

/// A syntax error of the document's tree: an ERROR node, or a MISSING token.
struct SyntaxError {
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    std::string message;
};

/// ERROR and MISSING nodes, in document order, at most `limit`.
std::vector<SyntaxError> syntax_errors(const DocView& view, std::size_t limit = 200);

/// A diagnostic from the index or the types rather than the parse.
struct IndexDiagnostic {
    std::uint32_t begin = 0; // bytes of the document
    std::uint32_t end = 0;
    int severity = 2; // warning
    std::string code;
    std::string message;

    friend bool operator==(const IndexDiagnostic&, const IndexDiagnostic&) = default;
};

/// What the type engine is certain of (none beside a syntax error: infer()
/// reports nothing for a tree with one). Throws `Cancelled` when `stop` fires.
std::vector<IndexDiagnostic> type_diagnostics(const DocView& view, const std::stop_token& stop);

/// The diagnostics of `view` as a client has them: its syntax errors, then `extra`.
rpc::MutVal diagnostic_items(rpc::MutDoc& out, const DocView& view, text::PositionEncoding encoding,
                             const std::vector<IndexDiagnostic>& extra);

/// `params` of `textDocument/publishDiagnostics` for `view`, with the same.
rpc::MutVal diagnostics_params(rpc::MutDoc& out, const DocView& view,
                               text::PositionEncoding encoding,
                               const std::vector<IndexDiagnostic>& extra = {});

/// Declared layer violations (ulsp.toml [layers.*]) starting in `relative`
/// (workspace-relative), each on the first line of its definition in
/// `view`'s text (a file-level import: line 1).
std::vector<IndexDiagnostic> layer_diagnostics(const DocView& view,
                                               const indexer::IndexSnapshot& snap,
                                               const std::filesystem::path& root,
                                               std::string_view relative);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_FEATURES_HPP
