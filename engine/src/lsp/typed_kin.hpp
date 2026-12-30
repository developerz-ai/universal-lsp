// The definitions that are renamed with a method or a function and that only an editor has: the
// override, the body, the overload that was typed and not saved. The index says what goes together
// of what it has read (index/name_family.hpp); of this it has read nothing, and a rename that
// leaves one out breaks the code.
#ifndef ULSP_ENGINE_SRC_LSP_TYPED_KIN_HPP
#define ULSP_ENGINE_SRC_LSP_TYPED_KIN_HPP

#include "lsp/navigation.hpp"

#include <stop_token>
#include <vector>

namespace ulsp::lsp::detail {

struct TypedKin {
    /// Those that are of the symbol: without a row, but for a definition of the index that is one
    /// of them only since a base was typed.
    std::vector<Symbol> its;
    /// Those that may be. Nothing says that they are, or that they are not.
    std::vector<Symbol> perhaps;
};

/// Of the definitions called as `family` are, all one symbol, in the documents of their folder that
/// the index `snap` has not: those that go with one of them. `family` has a definition or more.
TypedKin typed_kin(Service& service, const indexer::SnapshotPtr& snap,
                   const std::vector<Symbol>& family, const std::stop_token& stop);

} // namespace ulsp::lsp::detail

#endif // ULSP_ENGINE_SRC_LSP_TYPED_KIN_HPP
