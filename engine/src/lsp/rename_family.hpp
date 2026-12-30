// All the definitions that one rename renames: those that the index says go together, and those
// that an editor has and nobody saved.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_FAMILY_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_FAMILY_HPP

#include "engine/index/name_family.hpp"
#include "lsp/navigation.hpp"

#include <stop_token>
#include <vector>

namespace ulsp::lsp::detail {

struct RenameFamily {
    /// What stands for them all: the one that was asked about, or, where the index has not that one
    /// and has another of them, this.
    Symbol symbol;
    /// Those of the index; empty where it has none.
    indexer::NameFamily indexed;
    /// Those that it has not.
    std::vector<Symbol> typed;

    /// Each of them, those of the index first and `symbol` before all.
    std::vector<Symbol> all(Service& service, const std::stop_token& stop) const;
};

/// What is renamed with `symbol`. Refuses where something outside of the workspace has the name, or
/// where a definition that was typed may be one of them.
RenameFamily rename_family(Service& service, const Symbol& symbol, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_FAMILY_HPP
