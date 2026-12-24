// What each request reads of the documents the client has open: which text the client
// sent before it must be in place when it starts. Its own document is always right (one
// serial, `document_lane`). A request that reads others' waits, on no worker, for every
// didOpen, didChange, didSave and didClose that came before it (rpc::Shared::reads):
// answered beside one of those, it has the lines of a text the client no longer has, and
// an edit of those lands in the wrong place.
#ifndef ULSP_ENGINE_SRC_LSP_METHOD_READS_HPP
#define ULSP_ENGINE_SRC_LSP_METHOD_READS_HPP

#include "engine/rpc/dispatcher.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace ulsp::lsp::detail {

enum class Reads : std::uint8_t {
    /// No open document, or only the one it names. What it says of other files is the
    /// index's: of the disk.
    its_own,
    /// Positions, names or spellings of any open document.
    every,
};

struct MethodReads {
    std::string_view method;
    Reads reads;
};

/// Every request the backend answers. By what its handler looks at: `Documents::find_path`
/// and `all`, and what is built on them (`Service::uri_for`, `open_view`, `Places`,
/// `resolve`), make it `every`.
inline constexpr std::array method_reads{
    MethodReads{"textDocument/documentSymbol", Reads::its_own},
    MethodReads{"textDocument/foldingRange", Reads::its_own},
    MethodReads{"textDocument/selectionRange", Reads::its_own},
    MethodReads{"textDocument/semanticTokens/full", Reads::its_own},
    MethodReads{"textDocument/semanticTokens/full/delta", Reads::its_own},
    MethodReads{"textDocument/semanticTokens/range", Reads::its_own},
    MethodReads{"textDocument/inlayHint", Reads::its_own},
    MethodReads{"textDocument/documentHighlight", Reads::its_own},
    MethodReads{"textDocument/codeLens", Reads::its_own}, // its counts are the index's
    MethodReads{"textDocument/hover", Reads::every},
    MethodReads{"textDocument/signatureHelp", Reads::every},
    MethodReads{"textDocument/completion", Reads::every}, // members other files declare
    MethodReads{"textDocument/definition", Reads::every},
    MethodReads{"textDocument/declaration", Reads::every},
    MethodReads{"textDocument/typeDefinition", Reads::every},
    MethodReads{"textDocument/implementation", Reads::every},
    MethodReads{"textDocument/references", Reads::every},
    MethodReads{"textDocument/prepareRename", Reads::every},
    MethodReads{"textDocument/rename", Reads::every},
    MethodReads{"textDocument/documentLink", Reads::every}, // a target as the client spells it
    MethodReads{"textDocument/prepareCallHierarchy", Reads::every},
    MethodReads{"callHierarchy/incomingCalls", Reads::every},
    MethodReads{"callHierarchy/outgoingCalls", Reads::every},
    MethodReads{"textDocument/prepareTypeHierarchy", Reads::every},
    MethodReads{"typeHierarchy/supertypes", Reads::every},
    MethodReads{"typeHierarchy/subtypes", Reads::every},
    MethodReads{"workspace/symbol", Reads::every},
    MethodReads{"ulsp/impact", Reads::every},
    MethodReads{"ulsp/status", Reads::every}, // it lists them
    MethodReads{"ulsp/settle", Reads::its_own},
    MethodReads{"ulsp/explore", Reads::its_own},
};

/// How `method` is run, `serial` its lane. Throws InvariantError when the table has no
/// row for it.
rpc::MethodOptions options_of(std::string_view method, rpc::SerialKey serial);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_METHOD_READS_HPP
