// What a rename collides with: another thing of the new name, in sight where that is written. One
// of the two hides the other from then on, and no compiler has to say so.
#ifndef ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP
#define ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct TakenNames {
    /// A variable or a parameter, a definition or an import of the file, each once, by path and
    /// offset: proven to be meant where the symbol is, or to be hidden by it from who means it. And
    /// what uses the name with nothing here that declares it, `fetch("/till")` of the browser's
    /// own, which would mean the symbol.
    std::vector<NameUse> declared;
    /// Of those what may stand beside the symbol all the same, for who calls it says with what: the
    /// overloads of Java, a variable of Kotlin whose type nobody says.
    std::vector<NameUse> beside{};
    /// The files that may have one and were not read, or not to their end, by path: `expired` said
    /// so, one took too long, or is not what was indexed.
    std::vector<std::uint32_t> unread{};
};

/// Where what `name` means now at one of `places` is declared. The name of symbol `node` stands at
/// `places`; one behind something (`till.load`) is not looked at. Reads the files that have the
/// word.
TakenNames taken_names(const IndexSnapshot& snap, std::uint32_t node,
                       std::span<const SitePlace> places, std::string_view name,
                       const NameScan& scan);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP
