// The definitions that have to be called the same: a method, what it overrides, and what overrides
// any of those (`overrides` edges). One of them renamed alone does not compile, or runs another.
// So does an attribute or constant that a class and one built on it both give, and a method of an
// enum that the body of a constant gives anew (index/name_kin.hpp), and a `defdelegate` of Elixir
// with the function it calls (index/delegates.hpp), and a declaration of C with each code of it
// (index/code_halves.hpp).
//
// A rename takes the whole family, and cannot where a base that is not indexed may declare the
// method too: a library calls it by the name it has there.
#ifndef ULSP_ENGINE_INDEX_NAME_FAMILY_HPP
#define ULSP_ENGINE_INDEX_NAME_FAMILY_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ulsp::indexer {

struct NameFamily {
    /// The one asked about, then those of its name that proven overrides link to it, or that an
    /// object has instead of it, near before far. One node for a C/C++ function's declarations.
    std::vector<std::uint32_t> nodes;
    /// Those and their other definitions in the same scope (symbol_parts.hpp), ascending: a
    /// reference that can mean several of these means the name all the same.
    std::vector<std::uint32_t> together;

    /// A method that something outside the index may declare as well.
    struct Outside {
        std::uint32_t node = 0;
        std::string base; // as its type names it; "" where nothing is named
        /// The method says itself that it overrides one, and none is indexed. Else it may.
        bool said = false;
    };

    std::vector<Outside> outside; // by the order of `nodes`
};

/// The family of `node`, a dense symbol node.
NameFamily name_family(const IndexSnapshot& snap, std::uint32_t node, const NameScan& scan);

/// Takes `definitions`, others of the name that whoever asks says are of `family`, into it, each
/// with its own. False when it has them all.
bool take_in(const IndexSnapshot& snap, NameFamily& family,
             std::span<const std::uint32_t> definitions, const NameScan& scan);

/// What each of the family is asked for, as one symbol's: a place is told once, and what is proven
/// of one of them is of all. Here and in family_sites() what a rename leaves (by_another_name) is
/// none of either.
NameUses family_uses(const IndexSnapshot& snap, const NameFamily& family, const NameScan& scan);

/// The reference sites of the family (settled_sites), one a place: certain where it can mean
/// nothing but one of them.
std::vector<ReferenceSite> family_sites(const IndexSnapshot& snap, const NameFamily& family,
                                        const NameScan& scan);

/// Where another language uses any of the family by a name made from its own (accessor_sites), one
/// a place: each is wrong once they have another name (accessor_uses.cpp).
std::vector<ReferenceSite> family_accessors(const IndexSnapshot& snap, const NameFamily& family);

/// short_sites() of them all, one a place (short_names.cpp).
std::vector<ReferenceSite> family_short_sites(const IndexSnapshot& snap, const NameFamily& family);

/// The words that a rename cannot write, though they are of the name. It asks at each of its
/// places: a file is gone through once for all of them.
class SharedWords {
public:
    /// Both must outlive it. Places are of the text that `scan` has, an editor's where one shows
    /// the file.
    SharedWords(const IndexSnapshot& snap, const NameScan& scan) : snap_(snap), scan_(scan) {}

    /// Whether the word at `begin` of `file` names two things, so that a rename of either breaks
    /// who uses the other: `:total` of Ruby's `delegate :total, to: :cart` two methods, `:till` of
    /// `factory :till` itself and the class it makes.
    bool has(std::uint32_t file, std::uint32_t begin);

    /// Whether it is another one that a framework runs the method `name` for (extract::kRun):
    /// `perform_later` of `perform`. `file` is one of code, no config.
    bool runs(std::uint32_t file, std::uint32_t begin, std::string_view name);

private:
    /// Of one file, by where they begin.
    struct Words {
        std::unordered_set<std::uint32_t> two;
        std::set<std::pair<std::uint32_t, std::string>> run; // with the method's name
    };

    const Words& of(std::uint32_t file);

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    std::unordered_map<std::uint32_t, Words> files_;
};

/// Whether `site`, one of family_sites() in a file of the text `text`, names the symbol without
/// spelling its name, so that no rename can write it and each breaks it: `belongs_to :customer` of
/// `Customer`. Ruby's bare `super` does not where the method around it is of the family.
bool says_otherwise(const IndexSnapshot& snap, const NameFamily& family, const ReferenceSite& site,
                    std::string_view text);

/// Whether an autoloader finds the type or module `row` by the name of the file it is in:
/// `app/models/customer.rb` of `Customer` (the `autoload` table of the language's plugin; what a
/// project sets besides is not read).
bool loaded_by_its_file(const IndexSnapshot& snap, analysis::index::Row row);

/// The places that hand a function, class or value of the top of a JavaScript, TypeScript or Lua
/// file out by the name it has: `module.exports = { open }`, `exports.open = open`, `return M`
/// after `M.open = open`. The key is a name of its own, and who imports the file has that one.
struct HandedOut {
    /// Each is renamed too: a use in another file that imports this one is, and would name nothing;
    /// or it reads a key that is the definition itself (`exports.open = () => {}`).
    /// A shorthand is written `{ start }` then, not `{ open: start }`.
    std::vector<NameUse> follows;
    /// Nobody who is written takes it from there: these stay, for who else reads the name (a
    /// framework its `render`, a library's user) has no other. A shorthand is not among them.
    std::vector<NameUse> stays;
    /// Files whose uses are not proven after all: they take the name from a file that hands it out
    /// in no way known here (`expose({ open })`). Ascending.
    std::vector<std::uint32_t> doubtful;
};

/// Those of `node`, where the names at `written` are about to be changed. `allowed`: whoever asks
/// says that every one of these means it, so none is doubtful. Throws BudgetExceeded for a file
/// that cannot be read in time.
HandedOut handed_out(const IndexSnapshot& snap, std::uint32_t node,
                     std::span<const SitePlace> written, bool allowed, const NameScan& scan);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_NAME_FAMILY_HPP
