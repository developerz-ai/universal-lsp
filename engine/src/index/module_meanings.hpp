// What the names of modules that code of Elixir writes mean, in a file or a template: `Till` below
// `alias Shop.Desk.Till`, `Desk.Till` below `alias Shop.Desk`, `{Low, Till}` behind `Shop.Desk`,
// `Till` in a `scope "/", Shop.Desk`, and what the macros of another file may bind. The one place
// that says it: who looks for the uses of a module (name_modules.cpp) and who renames one
// (module_spellings.hpp) ask here, so what the one tells of the other writes or refuses.
#ifndef ULSP_ENGINE_SRC_INDEX_MODULE_MEANINGS_HPP
#define ULSP_ENGINE_SRC_INDEX_MODULE_MEANINGS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/elixir_aliases.hpp"
#include "index/module_places.hpp"

#include <compare>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// Whether `name` can be a module's: `Till`, and `Shop.Desk.Till` where it may have `dots`.
bool module_name(std::string_view name, bool dots);

/// What an `alias` of some file binds, for the code that does not see the statement and may have
/// it all the same.
struct HandedAlias {
    std::string name;
    std::string whole;
    bool given = false; // the statement says the name itself, by `as:`
    /// The file with the `quote` of a macro that the statement is in: who uses the macro has it
    /// too. kNone for any other, which a template may have: its aliases are those of its module.
    std::uint32_t macro = analysis::extract::kNone;

    friend auto operator<=>(const HandedAlias&, const HandedAlias&) = default;
};

/// Whether the code at `at` is in a macro or a function: nowhere else is a `quote` that others run.
bool in_a_body(const analysis::extract::FileFacts& facts, std::uint32_t at);

/// Of one file. Borrows all it is given.
class ModuleMeanings {
public:
    /// One module that a name may mean.
    struct Way {
        std::string whole;   // of ElixirAliases, `unknown` and all
        bool bound = false;  // by an `alias` or the module around; else it is the module's own name
        bool given = false;  // the statement says the word itself, by `as:`
        bool sure = true;    // it means that one alone
        bool rooted = false; // behind `Elixir.`: no alias is asked what it means
    };

    /// The aliases of all files, in the order of HandedAlias. Asked for when a name needs them.
    using Handed = std::function<const std::vector<HandedAlias>&()>;

    /// Of file `file`, which holds `text`, that `facts` were read of.
    ModuleMeanings(const IndexSnapshot& snap, std::uint32_t file,
                   const analysis::extract::FileFacts& facts, std::string_view text, Handed handed);

    const ElixirAliases& aliases() const noexcept { return aliases_; }

    /// module_places() of the text, null before read(). Until then what is in_a_body() counts as in
    /// a `quote`.
    const ModulePlaces* places() const noexcept { return places_ ? &*places_ : nullptr; }

    const ModulePlaces& read(ModulePlaces places) { return places_.emplace(std::move(places)); }

    /// What the module `path` that code at `at` writes may be, each a whole name.
    std::vector<Way> of(std::string_view path, std::uint32_t at);
    /// The same of a place of places(), whatever stands before it and between its parts.
    std::vector<Way> of(const ModulePlace& place);
    /// Of what stands before `place`, which is `behind` it, or `routed`.
    Way before(const ModulePlace& place) const;

    /// Whether the text may have a `scope "/", Shop do` or a `resources "/", Till, alias: Shop do`,
    /// which goes before what stands in it.
    bool routes();

    /// Whether `whole` may be the module `subject`: is it, or ends like it below what is unknown.
    static bool may_be(std::string_view whole, std::string_view subject);

private:
    bool quoted(std::uint32_t at) const {
        return places_ ? places_->quoted(at) : in_a_body(facts_, at);
    }

    /// The files with the modules of this workspace whose macros the file has at hand.
    const std::set<std::uint32_t>& macros_from();
    /// Whether what `file` quotes may be code of this one: it is one of those, or some code that
    /// makes code leads from them to it.
    bool may_run(std::uint32_t file);

    const IndexSnapshot& snap_;
    std::uint32_t file_;
    const analysis::extract::FileFacts& facts_;
    std::string_view text_;
    Handed handed_;
    ElixirAliases aliases_;
    std::optional<ModulePlaces> places_;
    std::optional<std::set<std::uint32_t>> macros_from_;
    std::optional<std::set<std::uint32_t>> may_run_;
    std::optional<bool> routes_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_MODULE_MEANINGS_HPP
