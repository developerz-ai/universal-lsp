// What the syntax around one spelled name says it is: prose, a local variable,
// a member of some value, a name reached through a path, or a plain name. It
// proves nothing about which definition is meant (index/name_uses.cpp joins it
// with the facts and the graph); it says what the name cannot be.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_SYNTAX_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_SYNTAX_HPP

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/prose.hpp"
#include "analysis/parse/language_registry.hpp"
#include "analysis/parse/locals.hpp"
#include "analysis/parse/quoted_types.hpp"
#include "engine/index/read_places.hpp"
#include "index/file_tables.hpp"
#include "index/module_objects.hpp"
#include "index/syntax_answers.hpp"
#include "index/syntax_text.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::indexer {

using analysis::extract::name_byte;

/// Whether text[begin, end) is a word by itself, no part of a longer name.
bool whole_word(std::string_view text, std::size_t begin, std::size_t end) noexcept;

/// Whether `word` is one somewhere in `text`, whatever longer name has it before.
bool has_word(std::string_view text, std::string_view word) noexcept;

/// Whether `text` has `name = await import(...)` or `name = require(...)`.
bool holds_module(std::string_view text, std::string_view name);

/// What is called where `name` is the label of an argument, `Till` of `Till(run = 1)`;
/// "new" where it goes unsaid. Nothing for any other place. Kotlin, C#, PHP: the names of
/// Swift's and Ruby's labels are nodes of their own, and Python's are references.
std::optional<std::string_view> labelled_call(std::string_view text, TSNode name);

/// The member that a clause of C# or PHP names with nothing before it (name_clauses.cpp), with the
/// type it is of as `receiver` where the clause says it. Nothing for any other place.
std::optional<NamePlace> named_in_a_clause(std::string_view text, TSNode name,
                                           std::string_view language);

/// What is called with `name` among what it is given, "" for a macro of Rust: NamePlace::given.
/// Nothing for any other place.
std::optional<std::string_view> given_bare(std::string_view text, TSNode name,
                                           std::string_view language);

/// Whether text[begin, begin + length) may be a shorthand, `{ price }`: it stands alone between a
/// brace or comma and the next. What may be a comment on either side of it says nothing: the syntax
/// tells then.
bool may_be_shorthand(std::string_view text, std::uint32_t begin, std::size_t length);

/// Rust: whether `name` is one among what a macro is given, `vec![Till { run }]`, for which the
/// grammar has no node: the extraction reads the same (rust_token_refs).
bool shorthand_in_a_macro(std::string_view text, TSNode name);

/// Whether text[begin, begin + length) may be the last name of a member of C#'s `new { till.Level
/// }`: it ends what it is read of, and a brace or a comma follows.
bool may_be_projected(std::string_view text, std::uint32_t begin, std::size_t length);

/// Where what a member of C#'s `new { Level }` reads begins, if `name` is all that says how the
/// member is called: `till` of `new { till.Level }`. Nothing for any other place.
std::optional<std::uint32_t> projected(TSNode name);

/// The last word or sign of `code`, the head of an import statement, "" for none: `as` of
/// `{ low as /* keep */`. A comment is neither. `hash`: `#` begins one, as in Python.
std::string_view last_token(std::string_view code, bool hash);

/// Whether the name at `at`, not 0, is run on what a cascade of Dart is of: `till..run()`,
/// `till?..run()`, and not the `...run` of a spread.
bool cascaded(std::string_view text, std::size_t at);

/// The calls whose labels are the fields of an object they are given, or ask for:
/// `replace(till, run=3)`, `till.copy(run = 3)`, `rows.filter(run=3)`.
bool sets_fields(std::string_view called);

/// A place that writes the name something is handed out by: the key of an object, `exports.open`.
struct HandOut {
    /// Something is given there; else it is only read again (`exports.open()`).
    bool given = false;
    /// By the module itself, for who imports the file; else by some other object (`run({ open })`).
    bool module = false;
    /// The bytes of what is given: the shorthand itself, `make` of `{ open: make }`.
    std::pair<std::uint32_t, std::uint32_t> value{};
    /// The name of a definition there (`exports.open = () => {}`, `{ open() {} }`): the subject's,
    /// or another's. FileNames::hand_outs() says it.
    bool defines = false;
    bool another = false;
    /// The variable that holds the object, or that it is reached through: `api` of
    /// `const api = { open }` and of `api.open()`. "" for none.
    std::string_view holder{};
};

/// What Swift's call gives in parentheses, `with: "x"`.
struct SwiftArgument {
    std::string label; // "" for none
    /// What the grammar calls it, as `line_string_literal`; "" for what is no literal.
    std::string_view literal;
};

/// What a method is given to that stands in no type (index/name_given.hpp): `till` of Ruby's `def
/// till.open`, `Till` of `Till.class_eval { def open }`.
struct GivenTo {
    std::string_view object; // as written
    bool itself = true;      // else it is a type, whose objects have the method
};

/// The value of something, as written, and what the grammar calls it.
struct ValueWritten {
    std::string_view type;
    std::string_view text;
};

/// A variable that is in sight somewhere.
struct InSight {
    std::uint32_t at = 0;           // where it is declared
    analysis::extract::Span within; // the scope that has it
};

/// What the syntax of one file's text says of places in it: known from `places`, or read from
/// its tree, which is parsed for the first question that is not. Borrows all it is given.
class NameSyntax {
public:
    /// `path` holds `text`, `content` is its hash, and `facts` are the text's, as is `prose`,
    /// where something is known of that.
    NameSyntax(ReadPlaces& places, std::string_view path, const analysis::parse::Language& language,
               const analysis::parse::LanguageRegistry& languages, std::string_view text,
               const core::Hash128& content, const analysis::extract::FileFacts& facts,
               std::stop_token stop, analysis::extract::ProseMap prose = {});
    ~NameSyntax() = default;
    NameSyntax(const NameSyntax&) = delete;
    NameSyntax& operator=(const NameSyntax&) = delete;
    NameSyntax(NameSyntax&&) = delete;
    NameSyntax& operator=(NameSyntax&&) = delete;

    /// What a key of Go has as its receiver where `struct{ Spec int }{Spec: 1}` says the field: a
    /// word that no type is called.
    static constexpr std::string_view kOwnField = "struct";

    /// Something is known of the place that begins at `begin`.
    bool knows(std::uint32_t begin) const { return answers_->knows(begin); }

    /// The place of the name spelled at bytes [begin, end).
    NamePlace at(std::uint32_t begin, std::uint32_t end);

    SyntaxNode node(std::uint32_t begin, std::uint32_t end);

    /// Whether the page around the program says what is at bytes [begin, end): PHP outside its
    /// tags.
    bool in_page(std::uint32_t begin, std::uint32_t end);

    /// What at() says where the index knows enough of the place to tell without the tree: it is in
    /// a comment or in a string, or a variable of PHP.
    std::optional<NamePlace> told(std::uint32_t begin, std::uint32_t end);

    SyntaxAttribute attribute(std::uint32_t at);

    /// Some scope of the file, the file's own included, has a variable `name`.
    bool declares(std::string_view name);

    /// The variable that `name` would mean at byte `at`, a definition or an import too where the
    /// language's query of its scopes has them.
    std::optional<InSight> in_sight(std::string_view name, std::uint32_t at);

    /// The type parameter `name` of the innermost declaration around byte `at` that has one, `T` in
    /// `class Box<T>`, and all of that declaration. Read from the tree each time.
    std::optional<InSight> type_parameter(std::string_view name, std::uint32_t at);

    /// Whether byte `at` is in a block that may run on another object, whose members a bare name
    /// means first: Kotlin's `with(till) { }`, Ruby's `till.instance_eval { }`. Read each time too.
    bool in_block(std::uint32_t at);

    /// The scope that has the definition at bytes [begin, end), not one it opens itself;
    /// nothing where no tree describes it.
    std::optional<SyntaxScope> scope_of(std::uint32_t begin, std::uint32_t end);

    /// The other name the value spelled at bytes [begin, end) is exported by there:
    /// `default` for the module's own value, nothing where it is not or by its own name.
    std::optional<std::string> exported_as(std::uint32_t begin, std::uint32_t end);

    /// Where the code before `at` ends: past blanks, and the comments among them.
    std::size_t code_before(std::uint32_t at);

    /// Whether hand_out() may say something of the name there, as far as what stands before it
    /// tells: most places are calls.
    bool may_hand_out(std::uint32_t begin, std::uint32_t end);

    /// What JavaScript, TypeScript or Lua hands out by the name spelled at bytes [begin, end).
    /// Nothing where it is no such name. Read from the tree each time: only a rename asks.
    std::optional<HandOut> hand_out(std::uint32_t begin, std::uint32_t end);

    /// Where another key `name` of the object begins that the one at `at` is of, `{ load() {},
    /// fetch: 1 }` of JavaScript or TypeScript. Read from the tree each time.
    std::optional<std::uint32_t> key_beside(std::string_view name, std::uint32_t at);

    /// What the method of Ruby whose name is at bytes [begin, end) is given to; nothing where that
    /// is the class around it, or nobody. Read from the tree each time (name_given.cpp).
    std::optional<GivenTo> given_to(std::uint32_t begin, std::uint32_t end);

    /// The value that the name at bytes [begin, end) is given there: `1` of Elixir's `[open: 1]`,
    /// `Shape.new` of Ruby's `S = Shape.new`; nothing for any other place. Read each time too.
    std::optional<ValueWritten> value_of(std::uint32_t begin, std::uint32_t end);

    /// What Elixir's innermost call around bytes [begin, end) is of, as written: `@compile` of
    /// `@compile {:inline, open: 1}`; "" where none is. Read each time too (name_elixir.cpp).
    std::string_view called_around(std::uint32_t begin, std::uint32_t end);

    /// What Swift's call of the name at bytes [begin, end) gives in parentheses; nothing where it
    /// is not called so. Read from the tree each time.
    std::optional<std::vector<SwiftArgument>> given(std::uint32_t begin, std::uint32_t end);

private:
    using Tree = SyntaxText::Tree;
    using Question = SyntaxAnswers::Question;

    /// What is known to `question`, else what `read` says, known from then on.
    template <class Read>
    auto said(const Question& question, const Read& read) -> decltype(read());

    /// The text parsed, once for each of these.
    const SyntaxText& parsed();

    /// Whether `prose_` can say anything of the place at bytes [begin, end).
    bool of_words(std::uint32_t begin, std::uint32_t end) const;
    /// Whether a string of the file may be one of Python's `__all__ = ["run"]`, which names things.
    bool lists_names();

    NamePlace read_place(std::uint32_t begin, std::uint32_t end);
    SyntaxNode read_node(std::uint32_t begin, std::uint32_t end);
    SyntaxAttribute read_attribute(std::uint32_t at);
    std::optional<SyntaxScope> read_scope(std::uint32_t begin, std::uint32_t end);
    std::optional<std::string> read_export(std::uint32_t begin, std::uint32_t end);

    NamePlace read(const Tree& tree, std::uint32_t begin, std::uint32_t end);
    /// What `name` is in a string that the language reads it from: `println!("{LIMIT}")`,
    /// `__all__ = ["run"]`, `till: "run | None"`. Nothing for any other.
    std::optional<NamePlace> read_by_a_string(const Tree& tree, TSNode node, std::uint32_t begin,
                                              std::string_view name);
    bool beside_import(const Tree& tree, std::uint32_t begin, std::uint32_t end) const;
    /// `m` of `const { run } = m` and `({ run: go } = m)`, for the name at bytes [begin, end); ""
    /// for any other place.
    std::string_view taken_out_of(const Tree& tree, std::uint32_t begin, std::uint32_t end) const;
    const Tree* covering(std::uint32_t offset);
    const analysis::parse::LocalsIndex* locals(const Tree& tree);
    /// Where the variable `node` names is declared, nullopt when it names none.
    std::optional<std::uint32_t> local(const Tree& tree, TSNode node);
    /// Of one of the trees of parsed().
    syntax::ModuleVariables& module_of(const Tree& tree);

    ReadPlaces& places_;
    const analysis::parse::Language& language_;
    const analysis::parse::LanguageRegistry& languages_;
    std::string_view text_;
    core::Hash128 content_;
    const analysis::extract::FileFacts& facts_;
    std::stop_token stop_;
    analysis::extract::ProseMap prose_;
    std::optional<bool> lists_names_; // Python's `__all__`, once asked
    std::shared_ptr<SyntaxAnswers> answers_;
    std::shared_ptr<const SyntaxText> text_read_;        // null until something is not known
    std::optional<analysis::parse::QuotedTypes> quoted_; // Python's, once asked for one
    std::map<const Tree*, syntax::ModuleVariables> modules_;
    FileTables tables_;
    /// Whether a scope of a tree has `global run`, by the name.
    std::map<std::tuple<const Tree*, std::size_t, std::string>, bool> outer_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_SYNTAX_HPP
