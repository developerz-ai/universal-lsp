// What stands against a rename and no use shows (index/mutation_safety.hpp), asked of the text that
// the editor has.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_UNSEEN_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_UNSEEN_HPP

#include "lsp/navigation.hpp"

#include <stop_token>
#include <string>
#include <vector>

namespace ulsp::lsp::detail {

/// Refuses the rename of `renamed`, all that go with `symbol`, where one of them is run by a name
/// that no code writes, or `new_name` would be, or where a part of the name makes others.
void refuse_unseen(Service& service, const Symbol& symbol, const std::vector<Symbol>& renamed,
                   const std::string& new_name, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_UNSEEN_HPP
