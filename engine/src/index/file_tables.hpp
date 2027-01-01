// What a file has by its name or place, each list gone through once, for the first place of a scan
// that asks: a file may write a name ten thousand times and define as much, and to go through it
// for each of them takes time with the square of its length.
#ifndef ULSP_ENGINE_SRC_INDEX_FILE_TABLES_HPP
#define ULSP_ENGINE_SRC_INDEX_FILE_TABLES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/support/strings.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/spans_at.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// The row of each definition of `facts`, those of `file` by another text than was indexed;
/// kNoIndex: the index has none of its key.
std::vector<analysis::index::Row> rows_now(const IndexSnapshot& snap, std::uint32_t file,
                                           const analysis::extract::FileFacts& facts);

/// Of one thread. Borrows the facts and their text.
class FileTables {
public:
    using Rows = std::vector<std::uint32_t>;

    FileTables(const analysis::extract::FileFacts& facts, std::string_view text)
        : facts_(facts), text_(text) {}

    /// The first import statement that holds all of [begin, end).
    std::optional<std::uint32_t> statement(std::uint32_t begin, std::uint32_t end);
    /// The import statements that may bind `name`, ascending: they have it, or the first part of
    /// what they bind is it.
    const Rows& imports_of(std::string_view name);
    /// The definitions whose name is written over byte `at`, ascending.
    Rows named_at(std::uint32_t at);
    /// What types `name` has where it is bound: rows of FileFacts::bindings.
    const Rows& bindings(std::string_view name);
    /// Whether a definition, a parameter or a binding is called `name`.
    bool declares(std::string_view name);
    /// Whether a function, a value or a class at the top of the file is.
    bool has_at_top(std::string_view name);
    /// The references by which definition `def` names its bases.
    const Rows& bases(std::uint32_t def);
    /// holds_module() (index/name_syntax.hpp) of the file's text.
    bool loads(std::string_view name);
    /// Whether the text may have `name` for a type parameter (type_parameter(),
    /// index/place_verdict.hpp): asked of a place for each symbol that it may mean.
    bool may_be_parameter(std::string_view name);
    /// Whether `spelled`, `self.run`, is given something in the text of definition `def`:
    /// `self.run = 1`, `self.run: int`.
    bool given_in(std::uint32_t def, std::string_view spelled);

private:
    const analysis::extract::FileFacts& facts_;
    std::string_view text_;
    std::optional<SpansAt> statements_;
    std::optional<analysis::FlatMap<std::string_view, Rows>> imports_;
    std::optional<SpansAt> names_;
    std::optional<analysis::FlatMap<std::string_view, Rows>> bindings_;
    std::optional<std::set<std::string_view>> declared_;
    std::optional<std::set<std::string_view>> at_top_;
    std::optional<analysis::FlatMap<std::uint32_t, Rows>> bases_;
    std::map<std::string, bool, std::less<>> loads_;
    std::map<std::string, bool, std::less<>> parameters_;
    std::map<std::pair<std::uint32_t, std::string>, bool> given_;
    Rows none_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_FILE_TABLES_HPP
