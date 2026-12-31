// The edits of several documents, as an answer gives them to the client that is to make them.
#ifndef ULSP_ENGINE_SRC_LSP_WORKSPACE_EDIT_HPP
#define ULSP_ENGINE_SRC_LSP_WORKSPACE_EDIT_HPP

#include "lsp/rename_local.hpp"
#include "lsp/service.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// The open documents as they are when an answer is begun. It reads them more than once, and an
/// edit that the client sent behind the request may come in between: what was found in one text is
/// nowhere in the next, or somewhere else.
class OpenTexts {
public:
    /// `documents` must outlive it.
    explicit OpenTexts(const Documents& documents)
        : documents_(documents), begun_(documents.all()) {}

    /// Throws `ContentModified` when one was edited, opened or closed since.
    void check() const;

private:
    const Documents& documents_;
    std::vector<ViewPtr> begun_;
};

/// A file that the client is to call otherwise; both are URIs.
struct FileRename {
    std::string from;
    std::string to;
};

/// A `WorkspaceEdit`. Each document's edits are of one text of it: `documentChanges` says
/// which, so that a client that has another by now applies none of them. `texts`: what was open
/// before the first of the edits was looked for. `renamed`, behind all of the edits, for a client
/// that takes it (ClientFeatures::renames_files).
rpc::MutVal workspace_edit(Service& service, rpc::MutDoc& out, const std::vector<Edit>& edits,
                           const OpenTexts& texts,
                           const std::optional<FileRename>& renamed = std::nullopt);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_WORKSPACE_EDIT_HPP
