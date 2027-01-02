// What a lookup answers (Outcome), and what it may land on: the kinds a reference's
// context accepts, and the names a file exports beyond its own.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_OUTCOME_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_OUTCOME_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "analysis/resolve/types.hpp"
#include "workspace.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

/// A reference's Tier 3 receiver type (FileFacts `receiver_type`).
struct TypeHint {
    extract::TypeVia via = extract::TypeVia::none;
    std::string_view text;
};

/// A type name as spelled in `file`, inside `enclosing`.
struct TypeIn {
    std::string_view type;
    FileId file = 0;
    std::uint32_t enclosing = extract::kNone;
    /// Byte offset it is read at; kNone: where `enclosing` starts.
    std::uint32_t at = extract::kNone;
    /// The class itself: its static members, not an instance's.
    bool itself = false;
    /// What it hands on (extract::wrapped), as `argument_in` spells it; empty: not told.
    std::string_view argument{};

    /// Where that is read, when not where `type` is: `Result<Row>` of a file whose `Result` is
    /// an alias in another one.
    struct Place {
        FileId file = 0;
        std::uint32_t enclosing = extract::kNone;
        std::uint32_t at = extract::kNone;
    };

    std::optional<Place> argument_in{};
    /// `type` is the library's, whatever a file calls so: made by the plugin's rules.
    bool library = false;
    /// The other places of the file it is written in (extract::Written), in each of which it has to
    /// mean the same.
    std::string_view also{};
    /// What extract::kGivenArgument stands for in it, and where that is read: `Row` in what
    /// `Listen<Row>` calls its listener with. Empty: not told.
    std::string_view given{};
    std::optional<Place> given_in{};
};

/// `targets` by what they are: the path of the file, the whole name, the kind, the place in the
/// text. A loop that asks for names on its way and can leave before the last goes so, or asks for
/// all: whom it came to is whom its file waits for, and an answer may be the first there is. No
/// other order is the same in a graph built afresh. An id is as late as its file, the entries of
/// a name begin with the file that was not saved for longest, and a row moves with what is written
/// above it. Guard: load_order_test.cpp.
std::vector<SymRef> in_own_order(Workspace& ws, std::vector<SymRef> targets);

/// Whether `asks(target)` holds for any: asked in that order, and no further than the first.
template <class Asks>
bool any_in_own_order(Workspace& ws, const std::vector<SymRef>& targets, Asks&& asks) {
    return targets.size() < 2 ? std::ranges::any_of(targets, asks) // most, and nothing to copy
                              : std::ranges::any_of(in_own_order(ws, targets), asks);
}

struct Outcome {
    enum class Kind : std::uint8_t { none, resolved, candidates, parked, over_cap, external };

    Kind kind = Kind::none;
    graph::Provenance provenance = graph::Provenance::resolved;
    /// What one target alone is, for who leaves out the others: how they were looked for.
    graph::Provenance alone = graph::Provenance::resolved;
    /// Of candidates: the reference is proven to mean one of them, whichever
    /// (closed_sets.cpp). Else they are what has the name, and it may mean none of them.
    bool closed = false;
    /// demote() was called: nothing closes them after that.
    bool in_doubt = false;
    std::vector<SymRef> targets;
    std::uint32_t count = 0;

    static Outcome of(std::vector<SymRef> targets, graph::Provenance certain);

    /// Nothing the index has, and nothing further out may answer.
    static Outcome park() {
        Outcome o;
        o.kind = Kind::parked;
        return o;
    }

    bool found() const noexcept { return kind == Kind::resolved || kind == Kind::candidates; }

    bool certain() const noexcept { return kind == Kind::resolved; }

    /// The one definition it is certain of. Nothing where that is a file or a crate, which a
    /// name can mean too: neither has a row, a type or members.
    std::optional<SymRef> definition() const {
        return certain() && targets.front().def != extract::kNone ? std::optional(targets.front())
                                                                  : std::nullopt;
    }

    /// A certain target becomes the one candidate, and of several it may be none: the evidence
    /// is incomplete.
    void demote();

    /// demote() where `doubted(target)` holds for any target. The rest are not asked, and which
    /// is first the files decide: one that asks for names takes the workspace too.
    template <class Doubted>
    void demote_if(Doubted&& doubted) {
        if (found() && std::ranges::any_of(targets, doubted)) {
            demote();
        }
    }

    template <class Doubted>
    void demote_if(Workspace& ws, Doubted&& doubted) {
        if (found() && any_in_own_order(ws, targets, doubted)) {
            demote();
        }
    }
};

/// Declared directly in a C++ namespace body.
bool in_namespace(const extract::FileFacts& facts, std::uint32_t def);

/// The definition whose body shows `def` by its bare name: its parent; the one around
/// its type for a constructor of Haskell, OCaml or Elm. `kNone` is the whole file.
std::uint32_t seen_in(const extract::FileFacts& facts, std::uint32_t def);

/// How near a definition is that a bare name finds: how many are around it, then where the block
/// begins that alone sees it (Defs::block).
using Nearness = std::pair<int, std::uint32_t>;

/// Of `def`, for a bare name at `at`. Nothing where it is of a TypeScript or JavaScript block that
/// is not around `at`, or an object's (extract::given_alone); the blocks of Rust and C are their
/// own lookups'.
std::optional<Nearness> nearness(const extract::FileFacts& facts, std::uint32_t def,
                                 std::uint32_t at);

/// What a read means where the way it is written says so: `this.size` a value in Java, Kotlin and
/// PHP, Java's `this::size` a method, Kotlin's either.
enum class Reading : std::uint8_t { either, value, method };

/// ECMAScript: which members of a class are asked for, an instance's or those of the class itself.
/// `static open()` hides no `open()` that an instance inherits.
enum class MemberSide : std::uint8_t { either, instances, statics };

/// `member`, found for a class of file `of`, is of the side that is not asked for.
/// Workspace::other_side has it from then on.
bool passed_over(Workspace& ws, SymRef member, MemberSide side, FileId of);

/// `o`, or where that has found nothing the member `name` of the other side: a guess. Nobody says
/// in JavaScript that `Till.open()` is not of an instance.
Outcome or_other_side(Workspace& ws, Outcome o, std::string_view name);

/// What `this` and `super` have in definition `enclosing` of `r`, inside of type `owner`: `either`
/// in what has no name there.
MemberSide side_of_this(const FileRecord& r, std::uint32_t owner, std::uint32_t enclosing);

/// `member` is in a type `called` of another file, and no import of that name in `file` is of its
/// package.
bool of_another_package(Workspace& ws, FileId file, SymRef member, Sid called);

/// Asks for one side as long as it lives.
class OfSide {
public:
    OfSide(MemberSide& at, MemberSide side) : at_(at), was_(std::exchange(at, side)) {}

    ~OfSide() { at_ = was_; }

    OfSide(const OfSide&) = delete;
    OfSide& operator=(const OfSide&) = delete;

private:
    MemberSide& at_;
    MemberSide was_;
};

/// Which definition kinds a reference context can land on.
bool accepts(extract::RefContext context, extract::DefKind kind,
             Reading reading = Reading::either) noexcept;
/// The same in code of `language`: Go's `Object(pod)` of an interface makes one of it.
bool accepts(std::string_view language, extract::RefContext context, extract::DefKind kind,
             Reading reading = Reading::either) noexcept;

/// Which of the two reference `ref` of `facts` names.
Reading reading_of(const extract::FileFacts& facts, std::uint32_t ref, std::string_view language);

/// How reference `ref` is looked for. In ECMAScript `new Till()` and `class A extends Till` name a
/// value as a read does, a class, a function or what a variable holds, and the nearest of them:
/// what it is found to be says which.
extract::RefContext looked_for_as(const extract::Refs& refs, std::uint32_t ref,
                                  extract::UnseenNames unseen_names);

/// What a name used as `context` is in ECMAScript: a value, and never an interface or an alias
/// (extract::names_value). Not told of a base, which is a type behind `implements`.
bool of_value(extract::RefContext context) noexcept;

/// ECMAScript: `o`, what a name may be, for a use of it as a value: `const Kit` and not the
/// `interface Kit` beside it. An interface alone stays.
Outcome values_of(Workspace& ws, Outcome o);

/// The same for a use as `context`. A type, a base and what `new` makes are no namespace: parked
/// where it is none else, as `Iterable<Row>` is the library's beside a `namespace Iterable` of
/// functions.
Outcome meant_as(Workspace& ws, Outcome o, extract::RefContext context);
/// The same for the base of a type. `value`: a class `extends` it, and of a class and an interface
/// that is the class; of a constant and an interface the one that made_by() says.
Outcome base_of(Workspace& ws, Outcome o, bool value);

/// `def` of `r` is a constructor that has its class's name, and a use of the name as `context`
/// is none of it: `Name` in `Name.get()` is the class. What runs one says so, and is asked of
/// Constructors (constructors.hpp). A call by the name alone runs one in Dart and C++; in Java
/// it is a method's that has the class's name too, which the facts do not tell from one.
bool constructor_unmeant(const FileRecord& r, std::uint32_t def, extract::RefContext context);

/// The same for a name C or C++ looks up in a scope. A function pointer or an
/// object is called through; a macro is in no scope (CppLookup::macro).
bool cpp_accepts(extract::RefContext context, extract::DefKind kind) noexcept;

/// Whether a type that is called, `Repo()`, gives one of it: there is no `new` to write.
bool makes_by_call(std::string_view language) noexcept;

/// The `get size()` among `found`, or beside it (`set size(n)`) in the same type; `of_class`:
/// its `static get size()`, which is another member.
std::optional<SymRef> getter_of(Workspace& ws, std::span<const SymRef> found, bool of_class);

/// A variable, a constant or a field, which may hold a function; an enum's member does not.
[[nodiscard]] bool may_hold_function(extract::DefKind kind) noexcept;
/// A variable of the language may hold a function, and `f()` calls what it holds.
[[nodiscard]] bool holds_functions(std::string_view language) noexcept;
/// Outside its type an enum's member is named through it (`Color.red`), as C's are not.
[[nodiscard]] bool names_constants_whole(std::string_view language) noexcept;

/// What only the package of `def`, a member of a type of `r`, sees: Java's with no word for it.
[[nodiscard]] bool package_only(const FileRecord& r, std::uint32_t def);
/// Where a member reached on a class's name says it is the class's (typed_receivers.cpp).
[[nodiscard]] bool marks_statics(std::string_view language) noexcept;
/// `name` is a path of types, `Outer.Inner` or `p1.Base`, in a language that writes them so and
/// whose imports bind no module: Java, Kotlin and Swift (type_names.cpp).
[[nodiscard]] bool is_type_path(std::string_view language, std::string_view name) noexcept;
/// The import statement that loads the module `type` is (extract::kModuleType; type_names.cpp).
[[nodiscard]] std::optional<std::size_t> loads(const extract::FileFacts& facts,
                                               std::string_view type);

/// C and C++, which share headers, scopes and the preprocessor.
inline bool c_family(std::string_view language) noexcept {
    return language == "c" || language == "cpp";
}

/// `facts`' re-export statements (spec and names), in order: a change to
/// them is a change to the file's export surface.
std::vector<std::string> reexports_of(StringPool& strings, const extract::FileFacts& facts);

/// Every name `facts` (the file `importer`) re-exports: the names a
/// `export { a } from` lists, every export of an `export * from` target
/// (transitively). A lookup of one of them through this file depends on its
/// re-export statements; the reverse index re-resolves those lookups by name.
/// `but`: lines of reexports_of(), sorted, whose statements are left out.
void reexported_names(Workspace& ws, std::string_view importer, std::string_view language,
                      const extract::FileFacts& facts, FlatSet<Sid>& out,
                      const std::vector<std::string>& but = {});

/// Every name that `file` shows to an `export * from` it: its own exports, and what it re-exports.
void shown_names(Workspace& ws, FileId file, FlatSet<Sid>& out);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_OUTCOME_HPP
