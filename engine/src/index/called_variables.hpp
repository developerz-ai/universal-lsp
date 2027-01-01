// Whether a call means a variable: `load()` calls Kotlin's `val load = { 3 }` and not a
// `val load = 3`, beside which a function of the name is still called.
#ifndef ULSP_ENGINE_SRC_INDEX_CALLED_VARIABLES_HPP
#define ULSP_ENGINE_SRC_INDEX_CALLED_VARIABLES_HPP

#include "engine/index/index_snapshot.hpp"

#include <optional>
#include <string_view>

namespace ulsp::indexer {

/// Whether what stands behind the name of a call begins its arguments.
bool begins_arguments(std::string_view behind, std::string_view language);

/// Whether the variable of Kotlin with `behind` after its name may be called: `: () -> Int` and
/// `= { 3 }`, and not `: Int`. Nothing where that is not told.
std::optional<bool> holds_a_function(const IndexSnapshot& snap, std::string_view behind);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_CALLED_VARIABLES_HPP
