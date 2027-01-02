// What an editor's rename of a module writes where that is named by less than its whole name
// (index/module_spellings.hpp), and where a file of another folder imports what is renamed.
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

/// Whether the text of a module of a script says `export` where it declares `name`: once that is
/// called otherwise so is what others import.
bool exports_by_its_name(const DocView& view, std::string_view name);

/// What makes the statement at `statement` of a script take `new_name` from its module and call it
/// as before: `{ sum as total }` for `{ total }`. Nothing but the statement is to be told from it.
/// None where it names nothing so, as `require("./total")`.
std::vector<Edit> taken_as_before(Places& places, const ViewPtr& view,
                                  analysis::extract::Span statement, std::string_view name,
                                  const std::string& new_name);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_MODULES_HPP
