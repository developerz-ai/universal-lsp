// How to read a Tier 3 receiver type hint (FileFacts Refs::receiver_type, Defs::type):
// what its text names, and the spellings that are no type's name.
#ifndef ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP
#define ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract {

/// How to read a Tier 3 type hint (types/annotate.hpp).
enum class TypeVia : std::uint8_t {
    none,
    /// The text names a type as the file spells it: `Store`.
    type,
    /// The text names a callee this file does not define: the type is what
    /// that function returns (its `Defs::type`, wherever it resolves).
    call_result,
    /// The text is a path through types from other files (types::FileTypes::
    /// foreign_path): `Repo find()` is what `find` of `Repo` returns, and
    /// `Repo . build()` what `build` of the class itself does. C++: an
    /// expression (src/extract/cpp_types.hpp) of what the member is called on.
    member_path,
};

/// Behind the name in a step that calls: what the calls of it here pass, for the resolver to choose
/// between the signatures of a TypeScript function. `pick;'a';n()` is what `pick('a', 1 + 2)`
/// gives, `pick;'a'|n()` what one with a string and one with a number do, `on;'data';c1(1)` what
/// `on` takes second in such a call, `pick()` that of a call without arguments. Each is `'row'` or
/// `=12`, written out, or a mark: `s` a string, `n` a number, `b` a boolean, `t` true, `f` false,
/// `u` null or undefined, `a` a list, `o` an object, `c` a function, `c1` one that says no type of
/// its one parameter, `O` an object of a class, `x` anything; `S`, `N`, `B`, `A` and `C` are what a
/// value's type says, not its text.
inline constexpr char kPasses = ';';
/// After kPasses: `make(...all)`, `make<Row>()`.
inline constexpr std::string_view kNotTold = "?";
/// Between two such calls.
inline constexpr char kOrPasses = '|';
/// Behind the list in Defs::parameters: what each parameter of one of several signatures accepts,
/// by the same marks (extract/typescript_accepts.hpp).
inline constexpr char kAccepts = '#';

struct Called {
    std::string_view name;
    std::optional<std::string_view> passed; // nullopt: not told
};

/// Of `pick;'a'()`, and of `pick;'a'` alone.
constexpr Called called(std::string_view step) noexcept {
    step.remove_suffix(step.ends_with("()") ? 2 : 0);
    const auto cut = std::min(step.find(kPasses), step.size());
    const auto passed = step.substr(std::min(cut + 1, step.size()));
    return {.name = step.substr(0, cut),
            .passed = passed == kNotTold ? std::nullopt : std::optional(passed)};
}

/// In a path, what parameter 1 of `boot` takes: `boot(1)`, `Hub start(1)`. As a Defs::receiver it
/// may be the first step: TypeScript's `boot(name, { tick() {} })`.
struct Taken {
    std::string_view callee; // empty: the step is no parameter
    std::uint32_t parameter = 0;
    std::optional<std::string_view> passed{}; // Called::passed of the call
};

constexpr Taken taken(std::string_view step) noexcept {
    const auto open = step.rfind('(');
    if (open == std::string_view::npos || !step.ends_with(')') || open + 2 >= step.size()) {
        return {}; // `boot()` is what it returns
    }
    std::uint32_t at = 0;
    for (const char c : step.substr(open + 1, step.size() - open - 2)) {
        if (c < '0' || c > '9' || at > 999) {
            return {};
        }
        at = at * 10 + static_cast<std::uint32_t>(c - '0');
    }
    const auto [name, passed] = called(step.substr(0, open));
    return {.callee = name,
            .parameter = at,
            .passed = name.size() == open ? std::nullopt : passed}; // an argument there is
}

/// `'row'` for a text in any quotes, for an argument as for a type. One that a step cannot hold,
/// with a blank or a comma in it, is told by a number of its own (FNV-1a). Empty for one with a
/// `\\`.
inline std::string passed_text(std::string_view quoted) {
    const auto text = quoted.size() < 2 ? std::string_view{} : quoted.substr(1, quoted.size() - 2);
    if (quoted.size() < 2 || text.find('\\') != std::string_view::npos) {
        return {};
    }
    constexpr std::size_t kLongest = 40;
    const auto plain = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == '-';
    };
    if (text.size() <= kLongest && std::ranges::all_of(text, plain)) {
        return "'" + std::string(text) + "'";
    }
    std::uint64_t hash = 0xcbf29ce484222325U;
    for (const char c : text) {
        hash = (hash ^ static_cast<unsigned char>(c)) * 0x100000001b3U;
    }
    return "'#" + std::to_string(hash) + "'";
}

/// `=12` for a number of digits alone; empty for any other.
inline std::string passed_number(std::string_view digits) {
    constexpr std::size_t kLongest = 18;
    const bool plain = !digits.empty() && digits.size() <= kLongest &&
                       std::ranges::all_of(digits, [](char c) { return c >= '0' && c <= '9'; });
    return plain ? "=" + std::string(digits) : std::string{};
}

/// The step of a member path that is the class itself, not an instance.
inline constexpr std::string_view kClassItself = ".";

/// `api` of the path `api .`: the object of a TypeScript or JavaScript member is that name, which
/// the file binds nowhere but maybe by an import. Said of a key, `const { load } = api`, and of
/// `window`; empty for any other path.
constexpr std::string_view name_itself(std::string_view path) noexcept {
    const auto end = path.find(' ');
    return end != std::string_view::npos && path.substr(end + 1) == kClassItself
               ? path.substr(0, end)
               : std::string_view{};
}

/// The receiver of a Java `case NAME:` when the type switched over is not told: NAME is
/// a member of some enum, or a constant in view.
inline constexpr std::string_view kCaseLabel = "?case";

/// The receiver of a key in `const { load } = deps` and `{ load: x }`: the object that is taken
/// apart or made, whose type Tier 3 says. Where it does not, the key is no reference.
inline constexpr std::string_view kObjectOfKey = "?{}";

/// The receiver of a Python `self.side` in a class that assigns it and has a base: the
/// `side` a base here declares, or the instance's own, and no other class's.
inline constexpr std::string_view kOwnAttribute = "?own";
/// The receiver of a keyword that runs a constructor from another one: `super(1)`, C#'s
/// `: base(1)`; `: this(1)`. How many arguments it gives follows, `?super/1`, unless a
/// spread one hides it.
inline constexpr std::string_view kBaseConstructor = "?super";
inline constexpr std::string_view kOwnConstructor = "?this";

/// The receiver of a name by which a framework hands a function's result: a parameter of a
/// pytest test (`def test_total(store)`), `usefixtures("store")`, the `:store` of FactoryBot's
/// `create(:store)` (`@reference.provided`). With more behind it, `?provided[]`, the name alone is
/// used: `create_list(:store, 3)` gives something else than that function does.
inline constexpr std::string_view kProvided = "?provided";

/// The receiver of an infix function: `has` of Kotlin's `flags has 4` is called on what stands
/// before it, whose type nothing here reads.
inline constexpr std::string_view kLeftOperand = "?infix";

/// In front of the receiver of what a framework runs for the call written there (plugin.lua
/// `runs`): `?run:SyncJob` is that of `perform`, for `SyncJob.perform_later(1)`. It is an instance
/// of the class, as the receiver type says; without one, of what class is not told. The call has
/// the same place under its own name.
inline constexpr std::string_view kRun = "?run:";

/// Whether `receiver` is one of the two that run a constructor.
constexpr bool runs_constructor(std::string_view receiver) noexcept {
    return receiver.starts_with(kBaseConstructor) || receiver.starts_with(kOwnConstructor);
}

/// Behind what a model calls an association of several, which the reference to its class has as its
/// receiver type: `lines[]` of `has_many :lines`. One of a single object is `cart`.
inline constexpr std::string_view kSeveral = "[]";

/// The receiver type of a member whose owner the type does not decide: a C++ `#if`
/// gives the value two, a Kotlin `T?` may take an extension instead.
inline constexpr std::string_view kUndecided = "?";
/// Of a Python name that an import binds and the file gives a value too, each value one that has no
/// such member: `except ImportError: db = _Db()`. The type is none (TypeVia::none).
inline constexpr std::string_view kOthersLack = "?import";
/// Of a script's `new Till().open()`: the receiver names the class that it is made of, and `Till`
/// alone would be the class itself. Kept where nothing told the type, which is none.
inline constexpr std::string_view kMade = "?new";
/// The `Defs::type` of a method that returns the object it is called on; `Promise<self>` of one
/// that returns a promise of it, `self me()` where another file has the `me` it calls on it.
inline constexpr std::string_view kSelfType = "self";
/// In front of what a function says that it is given is, `isOpen(d: Desk): d is OpenDesk`, or a
/// method that its object is, `this is OpenDesk`: `is:OpenDesk`, `is:this,OpenDesk`. What it gives
/// is a boolean, no type to look a member up in (resolve/type_guards.hpp).
inline constexpr std::string_view kTellsType = "is:";
inline constexpr std::string_view kTellsOfThis = "this,";
/// In front of a C type named by its tag: `struct:node` is `struct node`, or the union or
/// the enum of that tag, the three being one name space. `node` alone is the typedef.
inline constexpr std::string_view kTag = "struct:";

/// In front of a type declared in a class, a function or a namespace: `local:run.node` is C's
/// `struct node` that is written in `run`, `local:A.Store` Java's `Store` in the body of `A`,
/// by its qualified name. Tier 3 alone tells it from the file's.
inline constexpr std::string_view kLocalType = "local:";
/// In front of a type of the file, where a function of it declares one of that name too:
/// `file:struct:node`. With neither mark it is what the name means where it stands.
inline constexpr std::string_view kFileType = "file:";

/// In front of a type's name that the file does not write where the hint is read, but in a class
/// whose bases, or whose own types, may give it another meaning: `in:5:Kit` is `Kit` as the
/// definition in row 4 sees it, `in:0:Kit` as the file does. `in:0/5:Kit` is written in both, and
/// `in:*:Kit` in more places than are listed: one type only if it is the same in all of them.
/// Java, C#, Kotlin and Swift (types/places.hpp).
inline constexpr std::string_view kWrittenIn = "in:";
inline constexpr std::string_view kManyPlaces = "*";
inline constexpr char kNextPlace = '/';

struct Written {
    std::string_view places; // empty: where the hint is read
    std::string_view type;
};

constexpr Written written(std::string_view type) noexcept {
    if (!type.starts_with(kWrittenIn)) {
        return {.places = {}, .type = type};
    }
    type.remove_prefix(kWrittenIn.size());
    const auto end = type.find(':');
    return {.places = type.substr(0, end), .type = type.substr(end + 1)}; // npos + 1 is 0
}

/// The definition the first of `places` is, taken off them: 0xFFFFFFFF, no definition, for 0.
constexpr std::uint32_t next_place(std::string_view& places) noexcept {
    std::uint32_t row = 0;
    while (!places.empty() && places.front() != kNextPlace) {
        row = row * 10 + static_cast<std::uint32_t>(places.front() - '0');
        places.remove_prefix(1);
    }
    places.remove_prefix(places.empty() ? 0 : 1);
    return row - 1;
}

/// In front of what TypeScript's `await import("./cmd")` gives, the module: `import:./cmd`.
inline constexpr std::string_view kModuleType = "import:";

/// In front of a type that rests on members no declaration types, which any code that has
/// the object may write: `held:Box.api,.client;Second`. Each is a class and its member; the
/// class is `?` where it has no name to tell, and empty for a member of a module, a table or
/// an object of no class.
inline constexpr std::string_view kHeld = "held:";

/// In front of the callee of a TypeVia::call_result or a path that no code calls:
/// `provided:store` is what the framework hands under that name (kProvided).
inline constexpr std::string_view kProvidedType = "provided:";

struct Held {
    std::string_view members;
    std::string_view type;
};

/// A hint and the members it rests on; none for most.
constexpr Held held(std::string_view hint) noexcept {
    if (!hint.starts_with(kHeld)) {
        return {.members = {}, .type = hint};
    }
    hint.remove_prefix(kHeld.size());
    const auto end = hint.find(';');
    return {.members = hint.substr(0, end), .type = hint.substr(end + 1)}; // npos + 1 is 0
}

/// Where the first step of a member path ends: at a space, or in an argument (`Wrapped`), at a
/// comma, outside any `<..>`; its length when it has one step.
constexpr std::size_t first_step(std::string_view path) noexcept {
    std::size_t depth = 0;
    for (std::size_t i = 0; i < path.size(); ++i) {
        depth += path[i] == '<' ? 1U : 0U;
        depth -= path[i] == '>' && depth > 0 ? 1U : 0U;
        if (depth == 0 && (path[i] == ' ' || path[i] == ',')) {
            return i;
        }
    }
    return path.size();
}

/// `Option<Row>`: a library type and the one argument of it that it hands on (the plugin's
/// `types.wrappers`), which may be one too: `Arc<Mutex<Store>>`. Or a member path, its steps
/// apart by commas: `Arc<Store,.,new()>`.
struct Wrapped {
    std::string_view type;
    std::string_view argument; // empty: not told, or no such type
};

/// The argument in the `Defs::type` of a generic alias (`type Result<T> = io::Result<T>;`):
/// whatever its first parameter is given.
inline constexpr std::string_view kGivenArgument = "=";

constexpr Wrapped wrapped(std::string_view hint) noexcept {
    const auto open = hint.find('<');
    if (open == std::string_view::npos || !hint.ends_with('>')) {
        return {.type = hint, .argument = {}};
    }
    return {.type = hint.substr(0, open),
            .argument = hint.substr(open + 1, hint.size() - open - 2)};
}

/// In front of a path step that is no member but syntax: `'?`, `'await`, `'for`, `'[]`, a
/// pattern's name `'Some`, the parameter `'|map` of a function given to `map` (PassedTo), what a
/// function is called with `'(0)` (calls_with).
inline constexpr char kSyntaxStep = '\'';
inline constexpr std::string_view kAwaitStep = "'await";
inline constexpr std::string_view kIndexStep = "'[]";
inline constexpr char kPassedTo = '|';

/// `map_or:2`: the function that `map_or` calls is its second argument. That it is the first
/// goes without saying: `map`. The plugin's `types.wrappers[].passes` spell it so, and a step.
struct PassedTo {
    std::string_view method;
    std::uint32_t place = 1;
};

constexpr PassedTo passed_to(std::string_view spelled) noexcept {
    const auto colon = spelled.rfind(':');
    if (colon == std::string_view::npos || colon + 2 != spelled.size() || spelled.back() < '2' ||
        spelled.back() > '9') {
        return {.method = spelled};
    }
    return {.method = spelled.substr(0, colon),
            .place = static_cast<std::uint32_t>(spelled.back() - '0')};
}

/// How a type that names no class is spelled among those a function takes (Defs::parameters of
/// TypeScript, `Wrapped`): `()<Ctx,Next>` is a function that is called with those, and
/// `|<Handler,Auth>` one of several. kNoFunction is one that nobody calls, a `string`.
inline constexpr std::string_view kFunctionType = "()";
inline constexpr std::string_view kOneOf = "|";
inline constexpr std::string_view kNoFunction = "-";
/// In front of the last of them, where any number more may follow: `...Array<Rule>`.
inline constexpr std::string_view kRestOf = "...";
/// In the place of the list, `(:Handler<=>)`: called as a value of that type is.
inline constexpr std::string_view kCalledAs = "(:";
/// What is kCalledAs a kNoFunction: a shape, and the function behind its own signatures.
inline constexpr std::string_view kNothingCalls = "(:-)";

/// The step `'(0)`: what the function, which the type is, is called with first.
constexpr bool calls_with(std::string_view step) noexcept {
    return step.starts_with("'(");
}

/// A type that is written in place, `{ scene: Scene }`, and that no name says: where it begins and
/// how long it is, `{}:+9:16`, `{}:-300:16`. It is counted from the name of the definition around
/// the hint, which is the one that says it, or the one a reference is in; from the start of the
/// file where there is none. So a hint is the same after a save that only moves the text.
inline constexpr std::string_view kInPlace = "{}:";

inline std::string spelled_in_place(std::int64_t from, std::uint32_t length) {
    return std::string(kInPlace) + (from < 0 ? "" : "+") + std::to_string(from) + ":" +
           std::to_string(length);
}

struct InPlace {
    std::int64_t from = 0;
    std::uint32_t length = 0;
};

/// Of a type that starts with kInPlace.
constexpr InPlace in_place(std::string_view type) noexcept {
    type.remove_prefix(kInPlace.size());
    const bool before = type.starts_with('-');
    // Behind the sign or the colon, and no further: `{}:+9:16 scene2()` has a path behind it.
    const auto number = [](std::string_view digits) {
        std::int64_t out = 0;
        for (const char c : digits.substr(std::min(digits.size(), std::size_t{1}), 11)) {
            if (c < '0' || c > '9') {
                break;
            }
            out = out * 10 + (c - '0');
        }
        return out;
    };
    const auto colon = std::min(type.find(':'), type.size());
    const auto from = number(type.substr(0, colon));
    return {.from = before ? -from : from,
            .length = static_cast<std::uint32_t>(number(type.substr(colon)))};
}

/// The name in a hint, whatever stands in front of it.
constexpr std::string_view untagged(std::string_view hint) noexcept {
    hint = written(held(hint).type).type;
    for (const auto mark : {kFileType, kLocalType, kTag}) {
        hint.remove_prefix(hint.starts_with(mark) ? mark.size() : 0);
    }
    return hint;
}

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP
