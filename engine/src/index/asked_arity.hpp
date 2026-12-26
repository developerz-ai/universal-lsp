// `Path.join/2`: where how many arguments a function takes is part of its name, `join/1` and
// `join/2` of one module are two functions, and a question may say which of them it means.
#ifndef ULSP_ENGINE_SRC_INDEX_ASKED_ARITY_HPP
#define ULSP_ENGINE_SRC_INDEX_ASKED_ARITY_HPP

#include "engine/index/index_snapshot.hpp"

#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// `Path.join` and 2 of `Path.join/2`.
struct AskedArity {
    std::string_view name;
    unsigned count = 0;
};

/// Nothing where `spec` does not end in a number behind a `/`.
std::optional<AskedArity> arity_written(std::string_view spec);

/// Leaves of `rows` the functions that `count` arguments can be passed to. The default of `def
/// join(a, b \\ nil)` is that of every clause of the function.
void keep_arity(const IndexSnapshot& snap, unsigned count, std::vector<analysis::index::Row>& rows);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ASKED_ARITY_HPP
