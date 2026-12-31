// The files with Elixir code in them: what an `alias` of one gives to the code of another, and what
// each holds now, for a rename of a module (index/module_spellings.hpp).
#ifndef ULSP_ENGINE_SRC_INDEX_ELIXIR_FILES_HPP
#define ULSP_ENGINE_SRC_INDEX_ELIXIR_FILES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "engine/index/file_record.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "index/module_meanings.hpp"
#include "index/module_places.hpp"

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

/// A module, and what it is to be called.
struct RenamedModule {
    RenamedModule(const IndexSnapshot& snap, std::uint32_t node, std::string_view new_name);

    /// Whether `module` has another name once this one has: it is it, or stands in it. One that
    /// nothing here declares does where what is around it does, for a macro may have made it.
    bool takes_along(std::string_view module) const;
    /// Whether nothing here declares `module`, below this one's name, and a macro that this one
    /// runs may make it: then it is renamed too. Else it is a library's, or no module at all, as
    /// the name `Shop.PubSub` of a process.
    bool is_untold(std::string_view module) const;

    std::string name; // as its statement says it
    std::string renamed;
    std::string whole;
    std::string now;                             // the whole name it is to have
    std::set<std::string, std::less<>> inside{}; // the whole names of the modules that stand in it
    /// Those of the others below its name, `Shop.Desk.Till` with a `defmodule` of its own beside a
    /// `Desk` that stands in `Shop`: they keep them.
    std::set<std::string, std::less<>> apart{};
    bool makes_more = false; // by a macro, for all that is known of it
};

/// What the aliases of all files that are indexed may give to the code of another, in the order of
/// HandedAlias. One in a function counts as in a `quote` where its file has any, and none is told
/// to be `given`: no text is read.
std::vector<HandedAlias> handed_aliases(const IndexSnapshot& snap);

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

    /// What the aliases of all files may give of the module's name, as those are now, and what
    /// they bind its first word to, whatever that is.
    std::vector<HandedAlias> handed() const;

private:
    [[noreturn]] void unread(const FileRecord& record) const;
    const analysis::parse::Language& language(const FileRecord& record) const;
    /// Whether a statement, by its last word, may bind a name that the module is named through, or
    /// by what it binds the first word of that to another.
    bool binds_a_part(const analysis::extract::FileFacts& facts) const;

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    const RenamedModule& subject_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ELIXIR_FILES_HPP
