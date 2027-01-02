// The definitions that a renamed one would stand beside under one name where no bare name says so:
// in its own type, in one above or below that, whose method it would override or be overridden by,
// and in the other files of its package. The index tells them, and no file is read.
#ifndef ULSP_ENGINE_SRC_INDEX_TAKEN_BESIDE_HPP
#define ULSP_ENGINE_SRC_INDEX_TAKEN_BESIDE_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/side_by_side.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

struct TakenBeside {
    enum class Where : std::uint8_t {
        there, // in the same type, the same scope or the same package
        above, // in a type that this one is built on
        below, // in one that is built on this one
    };
    analysis::index::Row row = analysis::index::SymbolTable::kNoRow;
    Where where = Where::there;
    /// One of the two hides the other. Else both may stand side by side, by what they take, or it
    /// is not told whether they are of one program.
    bool one = true;
};

/// Whether two definitions of one text stand in one scope, where one would hide the other once they
/// are called the same: for a text that no index has.
bool hidden_in_one_scope(const analysis::extract::FileFacts& facts, std::uint32_t a,
                         std::uint32_t b);

/// Whether no type that is built on its own has `of` once that is called `name`: a private one of
/// Java, one of C# without a word, JavaScript's `#load`, Python's `__load`, but for that of a class
/// called by underscores alone, which mangles none. Not TypeScript's `private`, which is gone when
/// it runs. It says what `of` may be hidden by, and not what it hides.
bool own_alone(const DefinedIn& of, std::string_view name);

/// Those called `name` beside `nodes`, a symbol and what is renamed with it: each once, by row.
std::vector<TakenBeside> taken_beside(const IndexSnapshot& snap,
                                      std::span<const std::uint32_t> nodes, std::string_view name);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_TAKEN_BESIDE_HPP
