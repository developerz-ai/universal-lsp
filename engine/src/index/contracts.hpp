// The names that a library calls on a type which names no base for them: a plugin's
// `receivers.contracts`.
#ifndef ULSP_ENGINE_SRC_INDEX_CONTRACTS_HPP
#define ULSP_ENGINE_SRC_INDEX_CONTRACTS_HPP

#include "engine/index/index_snapshot.hpp"

#include <string_view>

namespace ulsp::indexer {

/// Whose contract method `row` is part of, `fmt.Stringer` of Go's `String()`; "" for none.
std::string_view contract_of(const IndexSnapshot& snap, analysis::index::Row row);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_CONTRACTS_HPP
