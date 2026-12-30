// What an editor's rename of a module writes where that is named by less than its whole name
// (index/module_spellings.hpp).
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_MODULES_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_MODULES_HPP

#include "engine/index/name_uses.hpp"
#include "lsp/navigation.hpp"
#include "lsp/rename_local.hpp"

#include <cstdint>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::lsp::detail {

/// The edits of those places, when `symbol` is a module. They say what stands there, whatever an
/// edge or the text has said of it, so the places are taken out of `sites` and of `uses`. Refuses
/// where one is not proven to mean the module, where no edit of the name says it, and where the new
/// name is something else already.
std::vector<Edit> module_edits(Service& service, Places& places, const Symbol& symbol,
                               const std::string& new_name, std::vector<Site>& sites,
                               indexer::NameUses& uses, const std::stop_token& stop);

/// Whether one of `edits` is of the name at `begin` of document `uri`.
bool writes(const std::vector<Edit>& edits, std::string_view uri, std::uint32_t begin);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_MODULES_HPP
