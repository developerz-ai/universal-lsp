// What an import of a script takes, through every file that hands it on: ECMAScript says which one
// that is. A name of the module's own goes before any that an `export *` has, and what no file here
// says, a module that is not indexed or a value without a name, is not told.
#ifndef ULSP_ENGINE_SRC_INDEX_SCRIPT_EXPORTS_HPP
#define ULSP_ENGINE_SRC_INDEX_SCRIPT_EXPORTS_HPP

#include "analysis/extract/file_facts.hpp"
#include "engine/index/index_snapshot.hpp"
#include "index/named_files.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// Definition (file, row of its facts); kNone for the row: all of the module.
using Exported = std::pair<std::uint32_t, std::uint32_t>;

struct Exports {
    /// One, or several where a file has a type and a value of the name, or two `export *` disagree.
    std::set<Exported> found;
    /// Those of `found` that a module on the way gives another name, whatever a later one calls
    /// them: `export { open as low }` and `export { low as open }`.
    std::set<Exported> renamed;
    /// Or something without a name: `export default memo(run)`, a module that `require` gives.
    bool unnamed = false;
    /// Of a file that does not say what it hands out by the name: `module.exports = api`.
    bool assumed = false;
    /// Whom it was asked of, by which name: a file, or a module that is none here.
    std::set<std::pair<std::uint32_t, std::string>> asked;
    std::set<std::pair<std::string, std::string>> away;
};

/// What the module calls the name that `imports.bound_names[at]`, of import `import`, binds:
/// `default`, extract::kWholeModule, or a name of its own; "": what `require` gives.
std::string_view exported_item(const analysis::extract::FileFacts& facts, std::uint32_t import,
                               std::uint32_t at);

/// It binds a value that has no name in its module: all of `require("./go")`.
bool without_a_name(const analysis::extract::FileFacts& facts, std::uint32_t import,
                    std::uint32_t at);

/// Whether what a statement calls `name` has another name, `as`, from there on. `default` is none,
/// so who hands a default on by some name, or imports it, says the definition's again.
bool gives_another(std::string_view name, std::string_view as);

/// Whether a script keeps what it calls `name` for itself, `class Door {}` beside `export * from
/// './a'`: who takes a `Door` from there gets the one of `a`.
bool kept_inside(const analysis::extract::FileFacts& facts, std::string_view name);

/// One question. Borrows the snapshot and `root`, the workspace's.
class ScriptExports {
public:
    ScriptExports(const IndexSnapshot& snap, const std::filesystem::path& root)
        : snap_(snap), root_(root) {}

    /// What import `import` of `file`, whose facts those are, takes as `item`; `rest`: what is then
    /// asked of that, `open` of `kit.open()` for `import * as kit`.
    Exports of(const analysis::extract::FileFacts& facts, std::uint32_t file, std::uint32_t import,
               std::string_view item, std::string rest = {});

    /// What the module that `file` calls `spec` hands out as `item`.
    Exports of_module(const analysis::extract::FileFacts& facts, std::uint32_t file,
                      std::string_view spec, std::string_view item);

private:
    using Facts = analysis::extract::FileFacts;

    /// The definitions of a file that an import of one name may take.
    struct Own {
        std::vector<std::uint32_t> handed; // said to be: `export function`, `exports.open = ...`
        std::vector<std::uint32_t> at_top; // `module.exports = { open }` is of one of these
        /// An object of the file has another: `const api = { open() {} }`.
        bool in_a_value = false;
    };

    /// What a file hands out as `item`, or, with `itself`, calls so for itself; `rest`: and what
    /// that is asked for in turn, `make` of `import make = Button.make`.
    struct Step {
        std::uint32_t file = 0;
        std::string item;
        std::string rest;
        bool itself = false;
        bool renamed = false; // Exports::renamed, by the modules so far
        bool by_star = false; // `export *` leads there, which hands on what the module exports

        friend auto operator<=>(const Step&, const Step&) = default;
    };

    const Facts& facts(std::uint32_t file) const;
    Exports all(); // of the steps to go
    void go(Step step);
    void look(const Step& step);
    /// Goes on from `step` with what import `import` of its file takes: `item` of its module.
    void follow(const Step& step, std::uint32_t import, std::string_view item);
    /// Follows what is imported as Step::item for all of the file, or handed on by that name;
    /// whether anything is.
    bool taken(const Step& step, bool handed_on);
    Own own_of(std::uint32_t file, std::string_view name) const;
    /// Whether the file has any.
    bool add(const Step& step, const Own& own);
    /// The same for who imports it, of a file that may not say what it hands out by the name.
    void hand_out(const Step& step, const Own& own);

    const IndexSnapshot& snap_;
    const std::filesystem::path& root_;
    std::map<std::uint32_t, NamedFiles> named_;
    std::vector<Step> next_;
    /// Where a star led to a definition that nothing says is exported: it counts where no other is
    /// found. Two of them that export the name nobody could import it from.
    std::vector<Step> unsaid_;
    std::set<Step> seen_; // a barrel may hand on itself
    std::uint32_t asking_ = 0;
    const Facts* own_ = nullptr; // of the file that asks
    Exports out_;
    std::set<Exported> by_name_; // those of what is found that are not renamed on every way
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SCRIPT_EXPORTS_HPP
