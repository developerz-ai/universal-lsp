// The files with Elixir code in them, as a rename of a module reads them
// (index/module_spellings.hpp): what each holds now, and what an `alias` of one gives to the code
// of another.
#ifndef ULSP_ENGINE_SRC_INDEX_ELIXIR_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_ELIXIR_FILES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/index/file_record.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "index/module_places.hpp"

#include <compare>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Whether `row` is a module or a protocol of Elixir.
bool elixir_module(const analysis::index::SymbolTable& t, analysis::index::Row row);

/// Whether `name` can be a module's: `Till`, and `Shop.Desk.Till` where it may have `dots`.
bool module_name(std::string_view name, bool dots);

/// A module, and what it is to be called.
struct RenamedModule {
    RenamedModule(const IndexSnapshot& snap, std::uint32_t node, std::string_view new_name);

    /// Whether `module` has another name once this one has: it is it, or stands in it.
    bool takes_along(std::string_view module) const;

    std::string name; // as its statement says it
    std::string renamed;
    std::string whole;
    std::string now;                             // the whole name it is to have
    std::set<std::string, std::less<>> inside{}; // the whole names of the modules that stand in it
};

/// What an `alias` of some file binds to the module, or to one that it is named through.
struct HandedAlias {
    std::string name;
    std::string whole;
    bool given = false; // the statement says the name itself, by `as:`
    /// The file with the `quote` of a macro that the statement is in: who uses the macro has it
    /// too. kNone for any other, which a template may have: its aliases are those of its module.
    std::uint32_t macro = analysis::extract::kNone;

    friend auto operator<=>(const HandedAlias&, const HandedAlias&) = default;
};

/// Borrows all it is given. Each throws BudgetExceeded for a file that is not read in time.
class ElixirFiles {
public:
    ElixirFiles(const IndexSnapshot& snap, const NameScan& scan, const RenamedModule& subject)
        : snap_(snap), scan_(scan), subject_(subject) {}

    static bool holds_code(const FileRecord& record);

    /// Of the `text` that `record`'s file holds now.
    ModulePlaces places(const FileRecord& record, std::string_view text) const;
    std::shared_ptr<const analysis::extract::FileFacts> facts(const FileRecord& record,
                                                              std::string_view text) const;

    /// Those of all files.
    std::vector<HandedAlias> handed() const;

private:
    [[noreturn]] void unread(const FileRecord& record) const;
    const analysis::parse::Language& language(const FileRecord& record) const;
    /// Whether a statement, by its last word, may bind a name that the module is named through.
    bool binds_a_part(const analysis::extract::FileFacts& facts) const;

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    const RenamedModule& subject_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ELIXIR_FILES_HPP
