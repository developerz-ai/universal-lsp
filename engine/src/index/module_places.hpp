// Where the code of an Elixir file, or of a template, names a module: `Till.open(1)`, `%Till{}`,
// `[Till]`, `alias Shop.{Low, Till}`, `<Till.card />`. What is no reference of the index is among
// them too, a type of a `@spec` or a name in a list, for a rename has to write each.
#ifndef ULSP_ENGINE_SRC_INDEX_MODULE_PLACES_HPP
#define ULSP_ENGINE_SRC_INDEX_MODULE_PLACES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"

#include <cstdint>
#include <optional>
#include <stop_token>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Views of the text that was read.
struct ModulePlace {
    enum class Kind : std::uint8_t {
        plain,
        behind, // `Low` of `Shop.{Low, Till}` and of `__MODULE__.Low`
        routed, // in a `scope "/", Shop do` of a router, which goes before what it means
    };
    std::uint32_t begin = 0;
    std::uint32_t end = 0;
    /// Where its first name is looked up: what an `alias` says is seen from its begin.
    std::uint32_t at = 0;
    Kind kind = Kind::plain;
    /// What is written before it (`behind`), the modules of the scopes from the outermost in.
    std::vector<std::string_view> before{};
    /// `Low` and `Till`, where the place is `Shop` of `Shop.{Low, Till}`.
    std::vector<std::string_view> items{};
};

struct ModulePlaces {
    std::vector<ModulePlace> places;             // in the order of the text
    std::vector<analysis::extract::Span> quotes; // `quote do ... end`, none in another

    bool quoted(std::uint32_t at) const;
};

/// Those of `text`, written in `language`, and of the templates and the code in it. Not the name
/// that a `defmodule` gives, nor the one behind `as:`. Nothing when `stop` or the time
/// (parse::TimeLimit) ran out first.
std::optional<ModulePlaces> module_places(const analysis::parse::Language& language,
                                          const analysis::parse::LanguageRegistry& languages,
                                          std::string_view text, const std::stop_token& stop);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_MODULE_PLACES_HPP
