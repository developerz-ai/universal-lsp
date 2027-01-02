// Whether the new name of an editor's rename is something else's already, beside one that is
// renamed or where that is used: by the index as the MCP tool asks it (index/taken_beside.hpp,
// index/taken_names.hpp), and by the text of a document for what is typed there and not saved.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_TAKEN_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_TAKEN_HPP

#include "engine/index/name_family.hpp"
#include "lsp/navigation.hpp"
#include "lsp/rename_sites.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// What is renamed, and where its name stands.
struct Renamed {
    const std::vector<Symbol>& symbols;
    const indexer::NameFamily& family; // those of them that the index has
    const std::vector<Site>& sites;
    const FilesByUri& files;
};

/// Refuses where something is called `new_name` already that would hide one of them, or be hidden
/// by it: twice `void Next()` in a class, or a parameter of that name where the old one is used.
void refuse_taken(Service& service, Places& places, const Renamed& renamed,
                  const std::string& new_name, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_TAKEN_HPP
