// The edits of several documents, as an answer gives them to the client that is to make them.
#ifndef ULSP_ENGINE_SRC_LSP_WORKSPACE_EDIT_HPP
#define ULSP_ENGINE_SRC_LSP_WORKSPACE_EDIT_HPP

#include "lsp/rename_local.hpp"
#include "lsp/service.hpp"

#include <vector>

namespace ulsp::lsp::detail {

/// A `WorkspaceEdit`. Each document's edits are of one text of it: `documentChanges` says
/// which, so that a client that has another by now applies none of them.
rpc::MutVal workspace_edit(Service& service, rpc::MutDoc& out, const std::vector<Edit>& edits);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_WORKSPACE_EDIT_HPP
