// PHP takes `OPEN()` for `open()` and `new TILL` for a Till: the name of a function, a class or a
// method is one whatever the case of its letters. A search by the name does not find those, so who
// writes looks for them on their own.
#ifndef ULSP_ENGINE_SRC_INDEX_OTHER_CASE_HPP
#define ULSP_ENGINE_SRC_INDEX_OTHER_CASE_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <span>
#include <string_view>

namespace ulsp::indexer {

/// Whether PHP takes the one for the other: the same but for the case of ASCII letters.
bool same_but_for_case(std::string_view a, std::string_view b);

/// Adds to NameUses::unexplained of each of `nodes` where a file of PHP may mean it and spells it
/// in another case. Reads the text of each such file; nothing for a symbol of another language.
void uses_in_another_case(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                          const NameScan& scan, std::span<NameUses> out);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_OTHER_CASE_HPP
