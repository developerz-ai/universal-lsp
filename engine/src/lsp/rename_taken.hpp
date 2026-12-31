// Whether the new name of an editor's rename is another definition's beside one that is renamed: by
// the index as the MCP tool asks it (index/taken_beside.hpp), and by the text of a document for
// what is typed there and not saved.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_TAKEN_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_TAKEN_HPP

#include "engine/index/name_family.hpp"
#include "lsp/navigation.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// Refuses where a definition is called `new_name` already that would hide one of `renamed`, or be
/// hidden by it: twice `void Next()` in a class. `family`: those of them that the index has.
void refuse_taken(Service& service, Places& places, const std::vector<Symbol>& renamed,
                  const indexer::NameFamily& family, const std::string& new_name,
                  const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_TAKEN_HPP
