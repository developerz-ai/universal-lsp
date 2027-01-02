// The names imports give a symbol: `start()` after `import { open as start } from './till'` is
// `open`, through a file that hands it on too, and `Till.open()` below `alias Shop.Desk.Till` of
// Elixir names `Shop.Desk.Till`.
#ifndef ULSP_ENGINE_SRC_INDEX_ALIASES_HPP
#define ULSP_ENGINE_SRC_INDEX_ALIASES_HPP

#include "engine/index/index_snapshot.hpp"
#include "index/elixir_aliases.hpp"
#include "index/named_files.hpp"
#include "index/single_refs.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// What is read of a file serves every symbol that is asked about.
class Aliases {
public:
    /// Of names, as the facts of the snapshot spell them.
    using Names = std::set<std::string_view>;

    /// `snap` must outlive it.
    explicit Aliases(const IndexSnapshot& snap) : snap_(snap) {}

    /// Whether reference `ref` of `file` is `target` by another name.
    bool at(analysis::index::Row target, std::uint32_t file,
            const analysis::extract::FileFacts& facts, std::uint32_t ref);

    /// What at() goes by is a name, which a scope may use two symbols of: `second()` of `import {
    /// open as second } from './b'` beside `first()`, the `open` of './a'. Which of them this one
    /// is, by the file that its import names: subject or another, open where that says it of both
    /// or of none. RefMeaning::of_edge where `source`, the node of the scope, uses `target` alone.
    RefMeaning which(analysis::index::Row target, std::uint32_t source, std::uint32_t file,
                     const analysis::extract::FileFacts& facts, std::uint32_t ref);

    /// What reference `ref` of `file` may be called where it is declared, by the imports it is
    /// taken through, its own name too. That it reaches a symbol from there an edge says; this
    /// says by which name.
    const Names& of(std::uint32_t file, const analysis::extract::FileFacts& facts,
                    std::uint32_t ref);

    /// Lets go of all that was read, and of what of() gave.
    void forget() {
        imports_.clear();
        names_.clear();
        modules_.clear();
        beside_.clear();
    }

private:
    using Files = std::vector<std::uint32_t>;

    /// What the imports of a file bind.
    struct Imports {
        struct Taken {
            std::string_view called; // where it is taken from
            std::uint32_t statement = 0;
        };

        std::unordered_map<std::string_view, std::vector<Taken>> bound; // by the name in the file
        std::vector<std::uint32_t> passing; // the statements `export * from './till'`
        Files from;                         // all that it imports
        std::optional<NamedFiles> files;    // named_by()'s, and what it said of each statement
        std::map<std::uint32_t, std::optional<Files>> named;
        std::optional<Files> passed; // passed_on()
    };

    /// A file of Elixir, and by the whole name of a module what a statement may call that: the last
    /// part alone where it stands in another.
    struct Modules {
        explicit Modules(const analysis::extract::FileFacts& facts) : aliases(facts, {}) {}

        ElixirAliases aliases;
        std::map<std::string, Names> names;
    };

    Imports& imports_of(std::uint32_t file);
    /// The files that `statement` of `file` names; nothing where nobody says, and it may be any
    /// that the file imports.
    const std::optional<Files>& named_by(std::uint32_t file, Imports& imports,
                                         std::uint32_t statement);
    /// The files that `file` hands all on of, each once, however many statements say so: each name
    /// that is asked about is looked for in every one.
    const Files& passed_on(std::uint32_t file, Imports& imports);
    const Names& module_names(std::uint32_t file, const analysis::extract::FileFacts& facts,
                              std::uint32_t ref);
    const Names& names(std::uint32_t file, std::string_view name, int hops);
    /// The files of what `source` uses beside `target` that is called the same.
    const CalledFiles& beside(analysis::index::Row target, std::uint32_t source);

    const IndexSnapshot& snap_;
    std::unordered_map<std::uint32_t, Imports> imports_;
    std::map<std::tuple<std::uint32_t, int, std::string_view>, Names> names_;
    std::map<std::uint32_t, Modules> modules_;
    std::map<std::pair<analysis::index::Row, std::uint32_t>, CalledFiles> beside_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_ALIASES_HPP
