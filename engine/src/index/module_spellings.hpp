// How code names a module by less than its whole name, and what a rename of it writes there.
//
// Elixir calls a module `Shop.Desk.Till` and `alias Shop.Desk.Till` binds `Till`, for that is what
// the name ends in. So `Till.open(1)` below the statement is as much a use of the name as the
// statement is, and names nothing once the module is called something else. No reference says so by
// its text, and who looks for the whole name in the text does not find it. Each name of a module in
// the files that may write this one is read here, by the aliases of the scope it stands in.
//
// PHP, C# and Scala name a namespace by its end too (`Desk\Till` below `use Shop\Desk`). Of those
// the places alone are told.
#ifndef ULSP_ENGINE_SRC_INDEX_MODULE_SPELLINGS_HPP
#define ULSP_ENGINE_SRC_INDEX_MODULE_SPELLINGS_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct ModuleSpelling {
    enum class How : std::uint8_t {
        proven,
        unproven,  // it may mean the module: its name is bound twice there, or by what a macro has
        unwritten, // no edit of the name says it: `Shop.{Low, Till}` once Till is in another module
        taken,     // the new name is something else there
    };
    NameUse use; // where `as` stands
    How how = How::proven;
    std::string as;
    std::string now; // what goes in its place; "" where nothing can
};

/// Whether the module `row`, of Elixir, may be called `name`: `Till`, and `Shop.Desk.Till` where
/// its statement says it whole. Nothing for any other definition, whose name is a word.
std::optional<bool> module_may_be_called(const IndexSnapshot& snap, analysis::index::Row row,
                                         std::string_view name);

/// Each place that names the module `node`, or by its name one that stands in it, and that is not
/// right as it is once it is called `new_name`; its own statement is none. By file, then offset;
/// none for what is no module. Files are read as they are now, and to their end, whatever `scan`
/// has to say of time: throws BudgetExceeded where one cannot be.
std::vector<ModuleSpelling> module_spellings(const IndexSnapshot& snap, std::uint32_t node,
                                             std::string_view new_name, const NameScan& scan);

/// The same of a namespace of PHP, C# or Scala: where the end of its name alone leads to what it
/// has (namespace_ends.cpp). All are `unwritten`.
std::vector<ModuleSpelling> namespace_ends(const IndexSnapshot& snap, analysis::index::Row row,
                                           const NameScan& scan);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_MODULE_SPELLINGS_HPP
