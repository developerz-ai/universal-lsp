// What a rename collides with: another thing of the new name, in sight where that is written. One
// of the two hides the other from then on, and no compiler has to say so.
#ifndef ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP
#define ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "index/taken_beside.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct TakenNames {
    /// A variable, a parameter or a type parameter, a definition or an import of the file, each
    /// once, by path and offset: proven to be meant where the symbol is, or to be hidden by it from
    /// who means it. And what uses the name with nothing here that declares it, `fetch("/till")` of
    /// the browser's own, which would mean the symbol.
    std::vector<NameUse> declared;
    /// Of those what may stand beside the symbol all the same, for who calls it says with what: the
    /// overloads of Java, a variable of Kotlin whose type nobody says. And a use that may mean a
    /// member from outside the workspace, which a type around it inherits.
    std::vector<NameUse> beside{};
    /// What no scope of the text declares, and would be meant all the same (index/far_names.hpp):
    /// each once, by row.
    std::vector<TakenBeside> elsewhere{};
    /// The files that may have one and were not read, or not to their end, by path: `expired` said
    /// so, one took too long, or is not what was indexed.
    std::vector<std::uint32_t> unread{};
    /// There are more of `declared` than anybody is told of.
    bool more = false;
    /// The same of `beside`, which stops nothing.
    bool more_beside = false;
};

/// Where what `name` means now at one of `places` is declared, and who would see the symbol by it.
/// The name of symbol `node`, and of `along`, what is renamed with it, stands at `places`; one
/// behind something (`till.load`) is not looked at. Reads the files that have the word, and those
/// where a type around a place has a member of the name from another file.
TakenNames taken_names(const IndexSnapshot& snap, std::uint32_t node,
                       std::span<const SitePlace> places, std::string_view name,
                       const NameScan& scan, std::span<const std::uint32_t> along = {});

/// What stands at `at` of `file`, whose text that is, with its line for a reader.
NameUse use_at(std::uint32_t file, std::string_view text, std::uint32_t at, std::size_t length);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TAKEN_NAMES_HPP
