// The names that a language gives their meaning: a constructor's, an operator's, what starts a
// program. By another one nothing runs the definition, and no use of the name says so: whoever
// renames a definition asks here first. And of the name that it is to get: whether that makes
// something else of it.
#ifndef ULSP_ENGINE_INDEX_FIXED_NAMES_HPP
#define ULSP_ENGINE_INDEX_FIXED_NAMES_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct FixedName {
    /// To be read behind the name: "is the language's name for the constructor of Till, ...".
    std::string why;
    /// The type it is a constructor of, which can be renamed; kNoRow for anything else, or where
    /// the index has no such type.
    analysis::index::Row type = analysis::index::SymbolTable::kNoRow;
};

/// Whether a type of kind `type` has constructors in `language`. A method called `constructor` of
/// TypeScript's `interface Till` or `type Till = { .. }` is one like any other.
bool has_constructors(std::string_view language, analysis::extract::DefKind type);

/// Why the name of `row` is the language's; nullopt for an ordinary one. That of a constructor
/// which is called as its type is ordinary: it is renamed with the type.
std::optional<FixedName> fixed_name(const IndexSnapshot& snap, analysis::index::Row row);

/// What a definition is by another name, where that is more than how it is called.
struct NewName {
    /// To be read behind the name: "is a word of the language itself, ...".
    std::string why;
    std::string fix;
    /// Who renames it may want just that: `label` is to be the `toString()` of its type. Else no
    /// code that uses it would work.
    bool may_be_meant = false;
    /// The uses that say it; none where the name alone does.
    std::vector<NameUse> uses{};
};

/// What `name` makes of the definition `row`, which stands by its name at `places`, as do its uses
/// and what is renamed with it; nothing for a name like any other. One alone where it may not be
/// meant, else all: who means the one has not said so of the next. Reads the file of `row` as it
/// would be, and for what Python makes of a private name the files that may write that.
std::vector<NewName> new_name(const IndexSnapshot& snap, analysis::index::Row row,
                              std::string_view name, std::span<const SitePlace> places,
                              const NameScan& scan);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_FIXED_NAMES_HPP
