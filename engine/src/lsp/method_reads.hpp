// What each request reads, and what its answer says when the index is not complete.
//
// Of the documents the client has open: which text the client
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

/// What an answer says of the workspace. While files wait to be indexed only the first may be
/// given as it is; `Service` answers with an error in place of what nobody knows yet, for LSP
/// has no other way to say it (docs/engine/lsp.md, "While the index is not complete").
enum class Claims : std::uint8_t {
    /// Nothing: it is about its document, or says itself how far the index is.
    nothing,
    /// What it finds is there; finding nothing says that nothing is.
    what_it_finds,
    /// The same of the name at the position: where no name is, nothing is the whole answer.
    what_it_finds_of_a_name,
    /// It is read as all there is: the references, the callers, the edits of a rename.
    all_there_is,
};

struct MethodReads {
    std::string_view method;
    Reads reads;
    Claims claims;
};

/// Every request the backend answers. By what its handler looks at: `Documents::find_path`
/// and `all`, and what is built on them (`Service::uri_for`, `open_view`, `Places`,
/// `resolve`), make it `every`.
inline constexpr std::array method_reads{
    MethodReads{"textDocument/documentSymbol", Reads::its_own, Claims::nothing},
    MethodReads{"textDocument/foldingRange", Reads::its_own, Claims::nothing},
    MethodReads{"textDocument/selectionRange", Reads::its_own, Claims::nothing},
    MethodReads{"textDocument/semanticTokens/full", Reads::its_own, Claims::nothing},
    MethodReads{"textDocument/semanticTokens/full/delta", Reads::its_own, Claims::nothing},
    MethodReads{"textDocument/semanticTokens/range", Reads::its_own, Claims::nothing},
    MethodReads{"textDocument/inlayHint", Reads::its_own, Claims::nothing},
    MethodReads{"textDocument/diagnostic", Reads::its_own,
                Claims::nothing}, // the client is told to ask again when there is more
    MethodReads{"textDocument/documentHighlight", Reads::its_own, Claims::nothing},
    MethodReads{"textDocument/codeLens", Reads::its_own,
                Claims::nothing}, // no count while files are missing
    MethodReads{"textDocument/hover", Reads::every, Claims::what_it_finds_of_a_name},
    MethodReads{"textDocument/signatureHelp", Reads::every, Claims::what_it_finds},
    MethodReads{"textDocument/completion", Reads::every,
                Claims::what_it_finds}, // members other files declare
    MethodReads{"textDocument/definition", Reads::every, Claims::what_it_finds_of_a_name},
    MethodReads{"textDocument/declaration", Reads::every, Claims::what_it_finds_of_a_name},
    MethodReads{"textDocument/typeDefinition", Reads::every, Claims::what_it_finds_of_a_name},
    MethodReads{"textDocument/implementation", Reads::every, Claims::all_there_is},
    MethodReads{"textDocument/references", Reads::every, Claims::all_there_is},
    MethodReads{"textDocument/prepareRename", Reads::every, Claims::nothing},
    MethodReads{"textDocument/rename", Reads::every, Claims::all_there_is},
    MethodReads{"textDocument/documentLink", Reads::every,
                Claims::nothing}, // a target as the client spells it
    MethodReads{"textDocument/prepareCallHierarchy", Reads::every, Claims::what_it_finds_of_a_name},
    MethodReads{"callHierarchy/incomingCalls", Reads::every, Claims::all_there_is},
    MethodReads{"callHierarchy/outgoingCalls", Reads::every, Claims::all_there_is},
    MethodReads{"textDocument/prepareTypeHierarchy", Reads::every, Claims::what_it_finds_of_a_name},
    MethodReads{"typeHierarchy/supertypes", Reads::every, Claims::all_there_is},
    MethodReads{"typeHierarchy/subtypes", Reads::every, Claims::all_there_is},
    MethodReads{"workspace/symbol", Reads::every, Claims::what_it_finds},
    MethodReads{"workspace/willRenameFiles", Reads::every, Claims::all_there_is},
    MethodReads{"ulsp/impact", Reads::every, Claims::all_there_is},
    MethodReads{"ulsp/status", Reads::every, Claims::nothing}, // it lists them
    MethodReads{"ulsp/settle", Reads::its_own, Claims::nothing},
    MethodReads{"ulsp/explore", Reads::its_own, Claims::nothing},
};

/// The row of `method`. Throws InvariantError when the table has none.
const MethodReads& reads_of(std::string_view method);

/// How `method` is run, `serial` its lane.
rpc::MethodOptions options_of(std::string_view method, rpc::SerialKey serial);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_METHOD_READS_HPP
