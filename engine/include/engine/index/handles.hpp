// The handle an answer calls a symbol by (ADR 0009): `#` and the first digits of its key's
// hash, six or as many more as it takes for no other live symbol of the table to share
// them. Six digits alone are shared by some pair of symbols from about 5,000 on, and
// by 300 pairs among 100,000: whoever read one of those handles would get the other symbol.
//
// Everything that prints a handle asks here. `SymbolKey::handle` is only the digits.
#ifndef ULSP_ENGINE_INDEX_HANDLES_HPP
#define ULSP_ENGINE_INDEX_HANDLES_HPP

#include "analysis/index/symbol_table.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

class Handles {
public:
    Handles() = default;

    /// One pass over the table's `key_prefix` column, so printing a handle is a lookup.
    explicit Handles(const analysis::index::SymbolTable& table);

    /// The handle of a live row of the table these were made from.
    std::string of(const analysis::index::SymbolTable& table, analysis::index::Row row) const;

private:
    /// `key_prefix` and row of every live row that shares its first six digits with
    /// another one, sorted.
    std::vector<std::pair<std::uint32_t, analysis::index::Row>> clashing_;
};

/// Live rows whose handle starts with `#` + `hex`, 1 to 32 lowercase hex digits: more than
/// one when `hex` was printed before another symbol came to share it. Nothing for any
/// other `hex`.
std::vector<analysis::index::Row> with_handle(const analysis::index::SymbolTable& table,
                                              std::string_view hex);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_HANDLES_HPP
