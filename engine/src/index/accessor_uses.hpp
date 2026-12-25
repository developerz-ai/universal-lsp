// What another language of its family calls a symbol, and where it may use it by that name
// without an edge. The edges by an accessor are callers.hpp's (alias_sites, accessor_sites).
#ifndef ULSP_ENGINE_SRC_INDEX_ACCESSOR_USES_HPP
#define ULSP_ENGINE_SRC_INDEX_ACCESSOR_USES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::indexer {

/// The names that its declaration gives `row` there, Kotlin's `@JvmName("other")`. They stay
/// what they are when it is renamed; an accessor's does not.
std::vector<std::string> given_names(const IndexSnapshot& snap, analysis::index::Row row);

/// Fills in NameUses::elsewhere of `node`: the uses of a given name, which the resolver does
/// not follow, and of an accessor's where too much is called so for it to guess.
void uses_elsewhere(const IndexSnapshot& snap, std::uint32_t node, const NameScan& scan,
                    NameUses& out);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ACCESSOR_USES_HPP
