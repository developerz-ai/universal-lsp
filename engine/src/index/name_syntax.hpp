// What the syntax around one spelled name says it is: prose, a local variable,
// a member of some value, a name reached through a path, or a plain name. It
// proves nothing about which definition is meant (index/name_uses.cpp joins it
// with the facts and the graph); it says what the name cannot be.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_SYNTAX_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_SYNTAX_HPP

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <cstdint>
#include <deque>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::name_byte;

/// Whether text[begin, end) is a word by itself, no part of a longer name.
bool whole_word(std::string_view text, std::size_t begin, std::size_t end) noexcept;

/// Whether `text` has `name = await import(...)` or `name = require(...)`.
bool holds_module(std::string_view text, std::string_view name);

/// What is called where `name` is the label of an argument, `Till` of `Till(run = 1)`;
/// "new" where it goes unsaid. Nothing for any other place. Kotlin, C#, PHP: the names of
/// Swift's and Ruby's labels are nodes of their own, and Python's are references.
std::optional<std::string_view> labelled_call(std::string_view text, TSNode name);

/// The calls whose labels are the fields of an object they are given, or ask for:
/// `replace(till, run=3)`, `till.copy(run = 3)`, `rows.filter(run=3)`.
bool sets_fields(std::string_view called);

struct NamePlace {
    enum class Kind : std::uint8_t {
        /// In a comment, in the prose of a string, or the language's own keyword.
        text,
        /// A string that is the name, or a dotted path ending in it: `"app.tasks.run"`.
        quoted,
        /// Another name that only contains this one: `my-run`, `run?`.
        other_name,
        /// A parameter or variable a function around it declares.
        local,
        /// `x.run`, `x->run`: `receiver` is what `x` is.
        member,
        /// `x::run`.
        path,
        /// `{ run: 1 }`, `.run = 1`, `<run>`: a member with no receiver to read.
        key,
        /// `f(run = 1)`: names a parameter of the call, or a member of what it makes;
        /// `receiver` is what is called.
        label,
        /// Any other code, and code no tree describes (a macro's body).
        plain,
    };

    Kind kind = Kind::plain;
    /// What stands before the accessor (`member`, `path`), as written, when it
    /// is a chain of names; `?` for any other expression.
    std::string_view receiver;
    /// A shorthand (`{ run }`, `const { run } = x`): a plain name and a key in one.
    bool shorthand = false;
    /// A shorthand that takes a value apart (`const { run } = x`), not one that builds it.
    bool pattern = false;
    /// Where the variable of a `local` is declared.
    std::uint32_t declared = 0;
    /// Beside a module the statement loads: `const { run } = await import('./run')`,
    /// `import('./run').then((m) => m.run())`.
    bool loaded = false;
    /// The language around it: a template's script, not the template. Null when no
    /// tree describes the place.
    const analysis::parse::Language* language = nullptr;
};

/// One file's text read as syntax. Parses on construction, embedded languages
/// (a Vue file's script) when a name lies in one. Borrows `text`, `facts` and
/// the languages.
class NameSyntax {
public:
    NameSyntax(const analysis::parse::Language& language,
               const analysis::parse::LanguageRegistry& languages, std::string_view text,
               const analysis::extract::FileFacts& facts, std::stop_token stop);
    ~NameSyntax() = default;
    NameSyntax(const NameSyntax&) = delete;
    NameSyntax& operator=(const NameSyntax&) = delete;
    NameSyntax(NameSyntax&&) = delete;
    NameSyntax& operator=(NameSyntax&&) = delete;

    /// The place of the name spelled at bytes [begin, end).
    const NamePlace& at(std::uint32_t begin, std::uint32_t end) {
        // Each symbol of one name asks it of the same place, one after the other.
        if (!last_ || begin != last_begin_ || end != last_end_) {
            Tree* tree = covering(begin);
            NamePlace place = tree == nullptr ? NamePlace{} : read(*tree, begin, end);
            place.language = tree == nullptr ? nullptr : tree->language;
            place.loaded = (place.shorthand || place.kind == NamePlace::Kind::key ||
                            place.kind == NamePlace::Kind::member) &&
                           beside_import(*tree, begin, end);
            last_ = std::move(place);
            last_begin_ = begin;
            last_end_ = end;
        }
        return *last_;
    }

    /// What the grammar calls the innermost node around a place and the one above it, and the
    /// language that is; empty where no tree describes the place.
    struct Node {
        std::string_view type;
        std::string_view above;
        std::string_view language;
    };

    Node node(std::uint32_t begin, std::uint32_t end);

    /// The attribute of a page's markup that `at` is in: its name as written (`@click`), and
    /// whether the place is in its value. "" for none.
    struct Attribute {
        std::string_view name;
        bool value = false;
    };

    Attribute attribute(std::uint32_t at);

    /// Some scope of the file, the file's own included, has a variable `name`.
    bool declares(std::string_view name);

    /// A tree and a scope of it; every file scope of one language is one, a page's scripts
    /// share it.
    using Scope = std::pair<const void*, std::uint32_t>;

    /// The scope that has the definition at bytes [begin, end), not one it opens itself;
    /// nothing where no tree describes it.
    std::optional<Scope> scope_of(std::uint32_t begin, std::uint32_t end);

    /// The other name the value spelled at bytes [begin, end) is exported by there:
    /// `default` for the module's own value, nothing where it is not or by its own name.
    std::optional<std::string> exported_as(std::uint32_t begin, std::uint32_t end);

private:
    /// One language's tree over the text, and its local scopes once asked for.
    struct Tree {
        const analysis::parse::Language* language = nullptr;
        analysis::parse::TreeHandle tree;
        /// The host text it covers; empty: all of it.
        std::vector<TSRange> ranges;
        std::optional<analysis::parse::LocalsIndex> locals;
        bool asked = false;
    };

    void embed();
    NamePlace read(Tree& tree, std::uint32_t begin, std::uint32_t end);
    /// What `name` is in a string that the language reads it from: `println!("{LIMIT}")`,
    /// `__all__ = ["run"]`. Nothing for any other.
    std::optional<NamePlace> read_by_a_string(Tree& tree, TSNode node, std::uint32_t begin,
                                              std::string_view name);
    bool beside_import(const Tree& tree, std::uint32_t begin, std::uint32_t end) const;
    Tree* covering(std::uint32_t offset);
    const analysis::parse::LocalsIndex* locals(Tree& tree);
    /// Where the variable `node` names is declared, nullopt when it names none.
    std::optional<std::uint32_t> local(Tree& tree, TSNode node);

    const analysis::parse::LanguageRegistry& languages_;
    std::string_view text_;
    const analysis::extract::FileFacts& facts_;
    std::stop_token stop_;
    std::deque<Tree> trees_; // the file's own first
    bool embedded_ = false;
    std::optional<NamePlace> last_; // what at() was asked last
    std::uint32_t last_begin_ = 0;
    std::uint32_t last_end_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_SYNTAX_HPP
