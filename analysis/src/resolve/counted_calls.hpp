// Elixir and Erlang: which functions of a name a call can mean, by how many arguments it passes.
// `join/1` and `join/2` are two functions, each of as many clauses as it has.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_COUNTED_CALLS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_COUNTED_CALLS_HPP

#include "outcome.hpp"
#include "workspace.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace ulsp::analysis::resolve {

/// Moves out of `found`, all that a place has of one name, the functions that cannot be given
/// `passed` arguments, behind those in `into`. None where that is not told.
void move_miscounted(Workspace& ws, std::vector<SymRef>& found, std::optional<std::uint8_t> passed,
                     std::vector<SymRef>& into);

/// `o`, what a call means, with `miscounted` as guesses where nothing certain takes it.
void add_miscounted(Outcome& o, std::vector<SymRef>& miscounted);

/// Whether `a` and `b`, of one name, are one function by what they take. Always in the languages
/// that count no arguments; no where one of the two is not told.
bool same_function(Workspace& ws, SymRef a, SymRef b);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_COUNTED_CALLS_HPP
