// The names that a language gives their meaning: a constructor's, an operator's, what starts a
// program. By another one nothing runs the definition, and no use of the name says so: whoever
// renames a definition asks here first.
#ifndef ULSP_ENGINE_INDEX_FIXED_NAMES_HPP
#define ULSP_ENGINE_INDEX_FIXED_NAMES_HPP

#include "engine/index/index_snapshot.hpp"

#include <optional>
#include <string>

namespace ulsp::indexer {

struct FixedName {
    /// To be read behind the name: "is the language's name for the constructor of Till, ...".
    std::string why;
    /// The type it is a constructor of, which can be renamed; kNoRow for anything else, or where
    /// the index has no such type.
    analysis::index::Row type = analysis::index::SymbolTable::kNoRow;
};

/// Why the name of `row` is the language's; nullopt for an ordinary one. That of a constructor
/// which is called as its type is ordinary: it is renamed with the type.
std::optional<FixedName> fixed_name(const IndexSnapshot& snap, analysis::index::Row row);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_FIXED_NAMES_HPP
