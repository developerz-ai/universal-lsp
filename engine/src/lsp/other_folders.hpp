// A workspace of several folders has an index for each, and none of them says what a file of
// another one means. A rename is of one folder: what another takes from it by the name would keep
// that, so it does not go through while one does, but for an import that says all there is to know.
#ifndef ULSP_ENGINE_SRC_LSP_OTHER_FOLDERS_HPP
#define ULSP_ENGINE_SRC_LSP_OTHER_FOLDERS_HPP

#include "lsp/navigation.hpp"
#include "lsp/rename_local.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// The edits by which the files and open documents of the other folders go on to have `symbols`,
/// which are renamed together: a script that takes one by its name from the module that declares it
/// calls it as before, `import { sum as total } from "../shop/total"`. Refuses while one has the
/// name from the folder of `symbols` in any other way, with no definition of its own that this is
/// proven to mean, or hands on all that a module of it has; while a member there overrides one of
/// them or is overridden, or would once it is called `new_name`; while the files of one are still
/// being indexed; and while something of one that may do so cannot be read.
std::vector<Edit> edits_elsewhere(Service& service, Places& places,
                                  const std::vector<Symbol>& symbols, const std::string& new_name,
                                  const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_OTHER_FOLDERS_HPP
