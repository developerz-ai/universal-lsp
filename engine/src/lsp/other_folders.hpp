// A workspace of several folders has an index for each, and none of them says what a file of
// another one means. A rename is of one folder: what another takes from it by the name would keep
// that, so it does not go through while one does.
#ifndef ULSP_ENGINE_SRC_LSP_OTHER_FOLDERS_HPP
#define ULSP_ENGINE_SRC_LSP_OTHER_FOLDERS_HPP

#include "lsp/navigation.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// While a file or an open document of another folder of the workspace imports from the folder of
/// `symbols`, which are renamed together, and writes their name, with no definition of its own that
/// this is proven to mean, or hands on all that a module of it has; while a member there overrides
/// one of them or is overridden, or would once it is called `new_name`; while the files of one are
/// still being indexed; and while something of one that may do so cannot be read.
void refuse_other_folders(Service& service, const std::vector<Symbol>& symbols,
                          const std::string& new_name, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_OTHER_FOLDERS_HPP
