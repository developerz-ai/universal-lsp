// The symbol a scan of the text looks for (index/name_verdict.hpp judges each place): its
// name, what else is called that, and the other definitions it is written in.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_SUBJECT_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_SUBJECT_HPP

#include "engine/core/once.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/symbol_parts.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::indexer {

/// A definition, and the simple name of the type it is declared in: "" for none.
using Namesake = std::pair<analysis::index::Row, std::string>;

/// Every definition of a name in languages that share names.
struct Namesakes {
    std::vector<Namesake> all; // by row
    /// The rows of `all` by SymbolTable::qname_sid, and by the type they are declared in: views
    /// into `all`.
    analysis::FlatMap<std::uint32_t, std::vector<analysis::index::Row>> by_qualified;
    analysis::FlatMap<std::string_view, std::vector<analysis::index::Row>> by_type;
    bool crowded = false; // crowded_name()
};

/// Those of each name, listed once: a scan may look for thousands of symbols of one name
/// (`affected` asks for all of a file, `map` for all that nothing uses). Thread-safe.
class NamesakeLists {
public:
    using List = std::shared_ptr<const Namesakes>;

    List of(const IndexSnapshot& snap, std::string_view name, std::string_view speech);

private:
    std::mutex mutex_;
    std::map<std::pair<std::string, std::string>, List> lists_;
};

/// engine/index/symbol_parts.hpp for many symbols: a file is read once for the words of all
/// its definitions, and the one whose scopes were asked about last is kept, those of one file
/// mostly come together. Borrows the snapshot and the scan.
class SymbolParts {
public:
    SymbolParts(const IndexSnapshot& snap, const NameScan& scan);
    ~SymbolParts();
    SymbolParts(const SymbolParts&) = delete;
    SymbolParts& operator=(const SymbolParts&) = delete;
    SymbolParts(SymbolParts&&) = delete;
    SymbolParts& operator=(SymbolParts&&) = delete;

    /// Whether `a` and `b` may be parts of one symbol, by the index alone: never two of one name
    /// in two modules or packages, nor two overloads but in C++.
    static bool possible(const IndexSnapshot& snap, analysis::index::Row a, analysis::index::Row b);

    using List = std::shared_ptr<const std::vector<SymbolPart>>;

    /// What defines one symbol, itself too, and what else has its name; each by row.
    struct Family {
        List parts;
        std::shared_ptr<const std::vector<Namesake>> others; // may have the parts too
        NamesakeLists::List called;                          // both
    };

    /// That of `row`; `called` are the definitions of its name. The definitions of one symbol
    /// share one: a file can have thousands, and be asked about all of them.
    const Family& of(analysis::index::Row row, const NamesakeLists::List& called);

private:
    struct File;
    struct Traits;

    const Traits& traits(analysis::index::Row row);
    /// Whether `row` is a definition of the symbol asked about last, and like the one that
    /// was: what is a part for that one is for it.
    bool as_last(analysis::index::Row row);
    /// Whether both may be parts of one symbol, where the language has a word that each says
    /// or a declaration without a body.
    bool written_so(analysis::index::Row a, analysis::index::Row b, const Traits& of_a);
    /// Whether definition `row` has no body. True when it cannot be read.
    bool bodiless(analysis::index::Row row);
    /// Whether one scope of their file has both; nothing when it cannot be read.
    std::optional<bool> one_scope(analysis::index::Row a, analysis::index::Row b);

    const IndexSnapshot& snap_;
    const NameScan& scan_;
    std::unique_ptr<File> file_;
    /// bodiless of every definition of a file; empty for one that cannot be read.
    std::map<std::uint32_t, std::vector<bool>> bodiless_;
    analysis::FlatMap<analysis::index::Row, std::unique_ptr<const Traits>> traits_;
    analysis::index::Row last_ = analysis::index::SymbolTable::kNoRow;
    Family family_; // of `last_`
};

/// How a reference is written: its receiver, that one's type, and which reference it is
/// where neither tells it from another.
using WrittenWay = std::tuple<std::string_view, std::string, std::uint32_t>;

/// An edge speaks for a scope, and for all it writes one way. `apart`: the scope may write
/// the name where no edge says so (NameSubject::crowded, a guess), so a receiver of another
/// type is another way, and so is each expression of none: `make().run(); it.get().run()`.
WrittenWay written_way(const analysis::extract::FileFacts& facts, std::uint32_t ref, bool apart);

// name_elixir.cpp
/// `Shop.Till`, `__MODULE__`: a module stands there, no value.
bool module_written(std::string_view text);
/// Whether reference `ref` of an Elixir file is the key of a struct or map.
bool elixir_key(const analysis::extract::FileFacts& facts, std::uint32_t ref);
/// The module whose key it is as the file writes it; "" where nothing says it.
std::string_view struct_written(const analysis::extract::FileFacts& facts, std::uint32_t ref);

/// So many definitions have the name that a reference whose receiver nothing tells is not
/// listed as a candidate of any (resolve::kCandidateCap): no edge says it is there.
bool crowded_name(const IndexSnapshot& snap, std::string_view name);

/// `{ run() {} }`, `new Source() { void run() {} }`: a method of an object whose type has no name
/// here; `row` may be kNoRow.
bool in_unnamed_object(const analysis::index::SymbolTable& t, analysis::index::Row row);

/// And it is not proven to override a method of a type that has one: it may be given as any type,
/// so whoever asks about a member of its name is told of it, and it of theirs.
bool of_any_type(const IndexSnapshot& snap, std::uint32_t node);

// name_abroad.cpp
/// Whether code of another language may use `row` by its bare name, as its plugin says
/// (`receivers.foreign_names`): what C links, what stands in C++'s `extern "C"`.
bool named_abroad(const IndexSnapshot& snap, analysis::index::Row row);

/// What a page and a style sheet name things by, and code only in a string.
enum class PageName : std::uint8_t {
    none,
    class_,  // `.btn`
    other,   // `#main`, `--gap`, `@keyframes spin`
    element, // the element of a page that has the id
};

/// The symbol a scan looks for.
struct NameSubject {
    NameSubject(const IndexSnapshot& snap, std::uint32_t node, NamesakeLists& lists,
                SymbolParts& parts);

    /// The other symbols of this name in its languages.
    auto namesakes() const {
        return std::views::filter(*family_.others,
                                  [this](const Namesake& other) { return !own(other.first); });
    }

    /// The one of them that definition `row` is; null when it is none.
    const Namesake* namesake(analysis::index::Row row) const;
    /// Whether one of them is declared in a type of that name, and those that are.
    bool namesake_in(std::string_view name_of_type) const;
    std::vector<analysis::index::Row> namesakes_in(std::string_view name_of_type) const;

    bool has_node(std::uint32_t node) const;
    bool in_file(std::uint32_t file) const;
    /// Whether a certain edge says that `file` uses it.
    bool used_in(const IndexSnapshot& snap, std::uint32_t file) const;

    /// Whether definition `row` is proven to be another of this symbol; nothing when it is
    /// of a different one.
    std::optional<bool> part(analysis::index::Row row) const;

    /// Go: the structs that have a field of the type's name, for they embed it or what does, and
    /// those where that is another's: by their names, each with the directories of its packages.
    struct FieldOwners {
        std::map<std::string, std::set<std::string>, std::less<>> ours;
        std::map<std::string, std::set<std::string>, std::less<>> others;
        /// The files with a struct of no name that embeds one of all these: `struct{ meta.Meta }`.
        std::set<std::uint32_t> unnamed;
    };

    /// From any thread (name_embedded.cpp).
    const FieldOwners& field_owners(const IndexSnapshot& snap) const;

    /// The definitions of its whole name, itself too: `open/1` and `open/2` of one module.
    std::span<const analysis::index::Row> of_whole_name(const IndexSnapshot& snap) const;

    /// The definitions of it, itself too, by row.
    const std::vector<SymbolPart>& parts() const { return *family_.parts; }

    std::string name;
    std::string qualified;
    /// What code calls Ruby's setter `total=` by (`till.total = 1`, `update(total: 1)`): `total`.
    std::string attribute;
    std::string language;
    std::vector<std::uint32_t> nodes; // one, or a C/C++ function's declarations
    std::vector<std::uint32_t> files; // theirs
    bool crowded = false;             // crowded_name()
    /// A method or a field: reached through its owner, or bare inside it.
    bool member = false;
    /// A constant or type declared in a type, reached both ways, or what a script gives an object:
    /// `kit.open = () => 1`.
    bool nested = false;
    /// Who has an object of its owner may read one that a class built on that gives anew: a member,
    /// and where a class's constants and types are attributes like any other those too.
    bool inherited = false;
    bool type = false;      // analysis::graph::names_type
    bool embedded = false;  // Go: a struct or an interface is built on it (is_embedded)
    bool file_only = false; // no other file can name it (C++ anonymous namespace)
    bool provider = false;  // a framework hands its result to who takes its name (pytest)
    /// Code of any other language may use it by its bare name (named_abroad).
    bool abroad = false;
    bool titled = false; // a test by its title (TestKind::titled), which no code names
    PageName page_name = PageName::none;
    /// Lua's `local run`: a name in scope, and the member of nothing.
    bool lexical = false;
    /// Elixir's `def` in the `quote` of a macro: whoever calls that has it, by a module's name that
    /// says nothing of where it stands.
    bool given_out = false;
    /// The type it is declared in: its simple name, "" for none.
    std::string owner;
    /// The function a function or type is declared in, and the only code that can name
    /// it: kNoRow for none, and where a nested one is visible outside (seen_outside).
    analysis::index::Row enclosing = analysis::index::SymbolTable::kNoRow;
    /// Itself, where a block or a callback alone sees it (FileFacts::block_of).
    analysis::index::Row blocked = analysis::index::SymbolTable::kNoRow;
    /// Itself, where it is of a program that a string of its file quotes
    /// (analysis::extract::FileFacts::quoted_at), which alone can name it; else kNoRow.
    analysis::index::Row quoted = analysis::index::SymbolTable::kNoRow;
    /// Itself, where it is a method of an example group of Ruby
    /// (analysis::extract::BlockScopes), which alone can name it, and what that includes.
    analysis::index::Row grouped = analysis::index::SymbolTable::kNoRow;
    /// A private member's outermost type, whose code alone can name it; "" for any other
    /// and where the language does not see to it (Python, Ruby, a C++ friend).
    std::string confined;

private:
    /// Whether definition `row` is of this symbol, proven or not.
    bool own(analysis::index::Row row) const {
        return std::ranges::binary_search(rows_, row) ||
               std::ranges::binary_search(parts(), row, {}, &SymbolPart::row);
    }

    std::vector<analysis::index::Row> rows_; // of `nodes`, sorted
    mutable core::Once field_owners_asked_;
    mutable FieldOwners field_owners_;
    SymbolParts::Family family_;
    /// The files of used_in(), sorted: read when it is first asked, for a name can be imported
    /// by as many files as use it.
    mutable core::Once used_in_asked_;
    mutable std::vector<std::uint32_t> used_in_;
};

/// Elixir, Erlang: whether what passes `passed` arguments is of another function of the subject's
/// whole name, by that alone: `open(n, 1)` is no `open/1` where there is an `open/2`, which of its
/// clauses it may run. False where none takes so many: it is being written.
bool calls_another(const IndexSnapshot& snap, const NameSubject& subject, unsigned passed);

/// The last part of the name of module `row`, by which code may call it (index/name_modules.cpp):
/// `Braces` of Elixir's `Shop.Desk.Braces`. "" for one that is no path, or always written whole.
std::string_view module_part(const IndexSnapshot& snap, analysis::index::Row row);

/// The other words that may mean `subject`: module_part(), and those that a framework runs it for
/// (plugin.lua `runs`), `perform_later` of `perform`.
std::vector<std::string_view> run_words(const IndexSnapshot& snap, const NameSubject& subject);

/// Whether an edge says that a type is built on one of `types`, dense nodes (name_embedded.cpp).
bool is_embedded(const IndexSnapshot& snap, std::span<const std::uint32_t> types);

/// What Ruby's setter `total=` is to the getter `total` of the same class: true where one word
/// declares both, `attr_accessor :total`; false for a `def total=(v)`, which may be renamed with
/// it or stay. Nothing for any other two.
std::optional<bool> setter_of(const IndexSnapshot& snap, analysis::index::Row getter,
                              analysis::index::Row setter);

/// The type `row` is declared in, one outside its body too; kNoRow for none.
analysis::index::Row type_of_member(const IndexSnapshot& snap, analysis::index::Row row);

/// The names of the types that one called `type` in a language that shares names with `language` is
/// built on, itself first and the nearest before the others, and no more than some hundreds of
/// those above them.
std::vector<std::string_view> built_on(const IndexSnapshot& snap, std::string_view type,
                                       std::string_view language);
/// Whether `type` is `base`, or may be built on it: too many are in between to tell.
bool is_built_on(const IndexSnapshot& snap, std::string_view type, std::string_view base,
                 std::string_view language);
/// Whether they are one, or one is built on the other. By their names: of two packages that each
/// have a `State` it says so too (types_meant.hpp knows better).
bool related_types(const IndexSnapshot& snap, std::string_view a, std::string_view b,
                   std::string_view language);
/// Swift: whether `a` and `b` are methods of one name, of one type or of related ones, that take
/// other arguments. The labels say which of them a call means, and no edge has asked for those: one
/// to `a` is no proof that `b` is not meant.
bool told_by_labels(const IndexSnapshot& snap, analysis::index::Row a, analysis::index::Row b);

/// Whether a function around `at` has a definition `name` that code there sees, none of `ours`: it
/// stands before what the file imports or has itself, and a bare `name` may mean it.
bool hidden_by_another(const analysis::extract::FileFacts& facts, std::string_view name,
                       std::uint32_t at, std::span<const std::uint32_t> ours);

/// The simple name of the type `row` is declared in, the enum of a member of its constant; "" for
/// none.
std::string owner_of(const analysis::index::SymbolTable& t, analysis::index::Row row);
/// `a.b::c` -> `c`, `App\Cart` -> `Cart`.
std::string_view last_part(std::string_view chain);
/// `a.b::c` -> `a`.
std::string_view first_part(std::string_view chain);
/// `a::run<T*>` -> `a::run`: a specialization is a case of its template.
std::string_view template_part(std::string_view qualified);
/// The simple name of what a qualified name is declared in: `A.b.run` -> `b`.
std::string_view owner_part(std::string_view qualified);
/// Languages in which a name may be given a value of another type than it was made with.
bool holds_anything(std::string_view language);
/// Languages in which how a name is written says whether a field is meant or a method: one never
/// overrides the other, and `this.size` is not `this.size()`.
bool fields_are_apart(std::string_view language);
/// Languages in which a file is a module: what an import takes is another file's.
bool files_are_modules(std::string_view language);
/// Languages whose imports say a definition by its whole name (`com.shop.Till`, `App\Till`),
/// whatever file that is in.
bool says_whole_names(std::string_view language);
/// Languages whose imports are followed to the definition that they take.
bool links_exactly(std::string_view language);
/// The definitions called `name` that `spec` of such an import says: overloads are several.
std::vector<analysis::index::Row> named_whole(const IndexSnapshot& snap, std::string_view name,
                                              std::string_view language, std::string_view spec);
/// Languages whose compiler refuses a private member's name outside its outermost type.
bool enforces_private(std::string_view language);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_SUBJECT_HPP
