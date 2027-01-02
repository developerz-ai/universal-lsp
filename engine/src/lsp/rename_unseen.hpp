// What stands against a rename and no use shows (index/mutation_safety.hpp), asked of the text that
// the editor has, and what a rename leaves as it is and has to say so.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_UNSEEN_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_UNSEEN_HPP

#include "engine/index/name_uses.hpp"
#include "lsp/navigation.hpp"
#include "lsp/rename_refusals.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// Refuses the rename of `renamed`, all that go with `symbol`, where one of them is run by a name
/// that no code writes, or `new_name` would be, or where a part of the name makes others.
void refuse_unseen(Service& service, const Symbol& symbol, const std::vector<Symbol>& renamed,
                   const std::string& new_name, const std::stop_token& stop);

/// Where the name of `symbol` stays once `edits` are made though it may mean the same there, for a
/// person: the strings that spell it, the members of values that are taken to have another, the
/// files that were not read. "" where it does nowhere.
std::string what_stays(Service& service, const Symbol& symbol, const indexer::NameUses& uses,
                       const EditedPlaces& edits);

/// Shows `message` to who works in the editor; nothing for "".
void show_info(Service& service, const std::string& message);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_UNSEEN_HPP
