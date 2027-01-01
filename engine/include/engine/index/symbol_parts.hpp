// One symbol written in several definitions: the parts of a C# partial class, a Ruby class or
// a C++ namespace opened again, what TypeScript merges, a setter beside its getter. No edge
// joins them (the declarations of a C or C++ function have one, QueryGraph::entity), and to
// rename one of them is to rename half. `rename` (MCP, LSP) and `edit_symbol` ask here.
//
// In one file the text proves it: one scope has both, and a name of a scope means one thing.
// Two files prove nothing, two programs of a repository may each have a `module Shop`: such a
// definition is told, and who asks says which it is.
#ifndef ULSP_ENGINE_INDEX_SYMBOL_PARTS_HPP
#define ULSP_ENGINE_INDEX_SYMBOL_PARTS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Whether functions of one name and scope are several in the language, told apart by their
/// parameters.
bool overloads(std::string_view language);

/// Whether a name of a scope means one thing there, whatever defines it again. In neither: the
/// languages whose instances or blocks may give it several meanings (Haskell, Terraform), which
/// nobody can tell from here, and those where a name and how many arguments it takes mean one thing
/// (analysis::extract::named_by_arity): the clauses of `open/1` in Elixir are one function.
bool one_meaning(std::string_view language);

struct SymbolPart {
    analysis::index::Row row = analysis::index::SymbolTable::kNoRow;
    /// False: it may be another symbol of that name.
    bool proven = false;
};

/// The other definitions of the symbol `row` defines, its QueryGraph::entity left out.
/// Reads its file, and theirs where only the text tells.
std::vector<SymbolPart> other_parts(const IndexSnapshot& snap, analysis::index::Row row,
                                    const NameScan& scan);

/// The same of each of `rows`, in their order: what has their name is listed once.
std::vector<std::vector<SymbolPart>> other_parts(const IndexSnapshot& snap,
                                                 std::span<const analysis::index::Row> rows,
                                                 const NameScan& scan);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_SYMBOL_PARTS_HPP
