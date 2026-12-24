// The calls that name a parameter: `total(items=all)` in any file. A rename of the parameter
// edits those proven to be of its function and refuses when one may be.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_LABELS_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_LABELS_HPP

#include "lsp/rename_local.hpp"

#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// Adds the edits of the calls that name the parameter `symbol`. Throws `RequestFailed`,
/// naming the places, when one is not proven.
void label_edits(Service& service, Places& places, const Symbol& symbol, std::string_view new_name,
                 const std::stop_token& stop, std::vector<Edit>& edits);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_LABELS_HPP
