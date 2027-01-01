// The file that a type is called after, in an editor's rename of that type (index/own_file.hpp).
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_OWN_FILE_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_OWN_FILE_HPP

#include "lsp/navigation.hpp"
#include "lsp/workspace_edit.hpp"

#include <optional>
#include <stop_token>
#include <string>

namespace ulsp::lsp::detail {

/// The new name of the file that `symbol` is in, where that has to go along once the one is called
/// `new_name`. The text that the editor shows says whether it has. Refuses where the client does
/// not say that it renames files, where the file is not saved yet, and where another has the name.
std::optional<FileRename> rename_own_file(Service& service, Places& places, const Symbol& symbol,
                                          const std::string& new_name, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_OWN_FILE_HPP
