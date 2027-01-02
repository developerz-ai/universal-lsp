// What a rename at a place of a document renames, or why nothing there can be.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_TARGET_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_TARGET_HPP

#include "lsp/navigation.hpp"

namespace ulsp::lsp::detail {

struct RenameTarget {
    Cursor cursor;
    Symbol symbol;
    /// Which index told so; null without one.
    indexer::SnapshotPtr snap;
};

/// The one proven definition under the cursor, or a refusal saying why not. `prepareRename` asks
/// this, and what is renamed with it (rename_family.hpp): what no new name can pass is refused
/// there.
RenameTarget rename_target(Service& service, const rpc::RequestContext& context,
                           const ViewPtr& view);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_TARGET_HPP
