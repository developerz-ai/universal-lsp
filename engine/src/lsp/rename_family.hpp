// All the definitions that one rename renames: those that the index says go together, and those
// that an editor has and nobody saved.
#ifndef ULSP_ENGINE_SRC_LSP_RENAME_FAMILY_HPP
#define ULSP_ENGINE_SRC_LSP_RENAME_FAMILY_HPP

#include "engine/index/name_family.hpp"
#include "lsp/navigation.hpp"

#include <set>
#include <stop_token>
#include <string>
#include <string_view>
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

/// The members of types in another folder of the workspace that override one of `renamed`, or are
/// overridden by one. No index ties the two: a type says a base by a name that nothing in its own
/// folder is called by, and in the other one a type is.
class FarKin {
public:
    /// `snap`: the index of their folder.
    FarKin(Service& service, const std::vector<Symbol>& renamed, const indexer::SnapshotPtr& snap,
           std::stop_token stop);

    /// Where those of `folder`, whose index is `snap`, that are called `name` stand:
    /// `file:///desk/low.py:4`.
    std::vector<std::string> in(const FolderPtr& folder, const indexer::SnapshotPtr& snap,
                                std::string_view language, const std::string& name);

private:
    bool meets(const indexer::SnapshotPtr& snap, const Symbol& other);
    /// What `type`, and what that is built on, say of bases that its folder has not.
    std::set<std::string> beyond(const Symbol& type);

    Service& service_;
    std::stop_token stop_;
    Places places_;
    std::set<std::string> types_; // theirs, and what is built on those
    std::set<std::string> bases_; // beyond() of theirs
};

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_RENAME_FAMILY_HPP
