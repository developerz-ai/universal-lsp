// The C macros whose text names a local of the function that uses them. After
// `#define CHECK(x) if (!(x)) { ret = -1; goto out; }` a function that says `CHECK(n)` has to
// have a `ret`, and no edit of the function shows it.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_MACROS_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_MACROS_HPP

#include "lsp/navigation.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// The `#define` lines (`uri:line`) of the macros used where the local `symbol` is seen, or
/// used by one of those, whose text has its name. Of any file of the workspace: which header
/// a unit reads first is not asked.
std::vector<std::string> macros_naming(Service& service, const Symbol& symbol,
                                       const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_MACROS_HPP
