// The names that a library calls on a type which names no base for them: a plugin's
// `receivers.contracts`.
#ifndef ULSP_ENGINE_SRC_INDEX_CONTRACTS_HPP
#define ULSP_ENGINE_SRC_INDEX_CONTRACTS_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <string_view>

namespace ulsp::indexer {

/// Whose contract method `row` is part of, `fmt.Stringer` of Go's `String()`; "" for none.
std::string_view contract_of(const IndexSnapshot& snap, analysis::index::Row row);
/// The same of the method once it is called `name`.
std::string_view contract_of(const IndexSnapshot& snap, analysis::index::Row row,
                             std::string_view name);
/// The same of method `def` of a text that no index has, once it is called `name`: by what this
/// text alone gives its type.
std::string_view contract_of(const analysis::parse::Language& language,
                             const analysis::extract::FileFacts& facts, std::uint32_t def,
                             std::string_view name);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_CONTRACTS_HPP
