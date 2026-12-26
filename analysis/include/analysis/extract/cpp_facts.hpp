// What C and C++ add to a file's facts (file_facts.hpp): the scopes names are
// declared in, the names that are no definition row, what the preprocessor does.
// Struct-of-arrays, as there.
#ifndef ULSP_ANALYSIS_EXTRACT_CPP_FACTS_HPP
#define ULSP_ANALYSIS_EXTRACT_CPP_FACTS_HPP

#include "analysis/extract/text_ref.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

/// The C++ scope a declaration sits in. Preprocessor branches and linkage
/// specifications are transparent: neither is a scope.
enum class CppScope : std::uint8_t {
    file,
    /// A named namespace: the same scope wherever it is reopened.
    space,
    anonymous,
    /// A class body.
    type,
    /// Function, lambda, statement, template parameters.
    block,
};

/// C++ using-directives as written, with the scope each one sits in.
/// Kotlin: the blocks whose bare names are looked for on an object first (@scope.receiver),
/// an outer one before those in it: `scope` is the block, `name` and `statement` the call it is
/// given to, or with CppScope::type the type of the object.
struct NamespaceDirectives {
    std::vector<StrRef> name;
    std::vector<Span> statement;
    std::vector<Span> scope;
    std::vector<CppScope> scope_kind;

    std::size_t size() const noexcept { return name.size(); }
};

/// A C++ namespace alias as written (`namespace fs = lib;`). The target is the
/// spelled path, resolved where the alias is declared, never where it is used.
/// C++, also the namespaces a macro opens, which no file that uses the macro shows: of
/// `#define LIB_BEGIN namespace lib {`, the names `lib`, with the target `#LIB_BEGIN`, and
/// `{LIB_BEGIN`; `}LIB_END` of `#define LIB_END }`; and `#LIB_BEGIN` and `#LIB_END` where
/// each stands alone on a line outside everything. These have no target. And the type a class
/// template's parameter defaults to: of `template <class V = N::T> struct Box`, the name `<Box`
/// with the target `0 N::T`, the number of the parameter first.
/// TypeScript and JavaScript: a name an export clause without a source gives another
/// (`export { make as open };`: `open`, whose target is `make`) or the same.
/// Kotlin: the class `@file:JvmName("Util")` puts the file's functions in, with no target.
struct NamespaceAliases {
    std::vector<StrRef> name;
    std::vector<StrRef> target;
    std::vector<Span> statement;
    std::vector<Span> scope;
    std::vector<CppScope> scope_kind;

    std::size_t size() const noexcept { return name.size(); }
};

/// `using a::f;` and `using enum E;`. An unscoped `enum E { red };` counts as
/// the latter: it declares its enumerators in the scope around it.
struct UsingDeclarations {
    std::vector<StrRef> path;
    std::vector<Span> statement;
    std::vector<Span> scope;
    std::vector<CppScope> scope_kind;
    /// 1: every enumerator of the enum `path`; 0: the name `path` ends in.
    std::vector<std::uint8_t> enumerators;

    std::size_t size() const noexcept { return path.size(); }
};

/// Names C and C++ declare that are no definition row (local variables, parameters,
/// template parameters, structured bindings), and type aliases, which are one too:
/// they hide a same-named definition further out. A block scope's are kept only
/// when a reference binds to them.
struct HiddenNames {
    std::vector<StrRef> name;
    /// Where the name becomes visible.
    std::vector<std::uint32_t> at;
    std::vector<Span> scope;
    std::vector<CppScope> scope_kind;
    /// `=` with the type an alias stands for, as src/extract/cpp_types.hpp spells it,
    /// alone for a template parameter and an alias that is not told; empty for the other
    /// names.
    std::vector<StrRef> type;

    std::size_t size() const noexcept { return name.size(); }
};

/// In CppArity: a parameter list that takes any number of further arguments.
inline constexpr std::uint8_t kAnyArity = 255;
/// In CppArity: an `#if` decides which parameters there are.
inline constexpr std::uint32_t kUnknownParameters = 0;

/// What else tells a declaration of a C or C++ function, or of a variable outside
/// functions, from another.
namespace cpp_shape {
/// Defined here, not only declared (`extern int x;`).
inline constexpr std::uint8_t body = 1;
/// C: `static`. A C++ one is Visibility::file.
inline constexpr std::uint8_t internal = 2;
} // namespace cpp_shape

/// Both hashes of a CppArity row, the one of the bare names above: what CppArity::types() gives.
using CppTypes = std::uint64_t;

/// How many arguments calls pass and functions take. A row the syntax does not
/// settle (a pack, an error between the parentheses) is absent: unknown.
struct CppArity {
    /// Call reference rows, sorted, and the arguments each passes.
    std::vector<std::uint32_t> call;
    std::vector<std::uint8_t> passed;
    /// Function and method definition rows, and those of variables outside
    /// functions and classes (called through, they take anything), sorted, and the
    /// arguments each needs and takes; `most` is kAnyArity for `...` and parameter
    /// packs.
    std::vector<std::uint32_t> function;
    std::vector<std::uint8_t> least;
    std::vector<std::uint8_t> most;
    /// A hash of the parameter types as spelled, and of a member's `const`, `&`
    /// and a template's head (no parameter names) and result: two functions of one name with other
    /// ones are overloads, or one spelled two ways: cpp_alike() tells.
    std::vector<std::uint32_t> parameters;
    /// The same without the path in front of each type's name; 0 where none has one, as in
    /// nearly every row: one byte in the cache.
    std::vector<std::uint32_t> bare;
    /// cpp_shape bits.
    std::vector<std::uint8_t> shape;

    /// What tells function `row` from its overloads: kUnknownParameters, or both hashes. Each has
    /// all its bits: 300 overloads of one name are 45 000 pairs, of which 16 bits took two for one.
    CppTypes types(std::size_t row) const {
        const auto spelled = parameters[row];
        const auto names = bare[row] == 0 ? spelled : bare[row];
        return CppTypes{names} << 32U | spelled;
    }
};

/// Of a CppArity::types() the half that leaves out the path in front of each type's name:
/// equal for `Row`, `shop::Row` and `bank::Row`.
constexpr std::uint32_t cpp_bare(CppTypes types) noexcept {
    return static_cast<std::uint32_t>(types >> 32U);
}

/// Whether two CppArity::types() may be one written two ways: the names are the same, and
/// one side has no path in front of any. `shop::Row` and `bank::Row` are two types.
constexpr bool cpp_alike(CppTypes a, CppTypes b) noexcept {
    const auto no_path = [](CppTypes t) { return cpp_bare(t) == static_cast<std::uint32_t>(t); };
    return a == b || (cpp_bare(a) == cpp_bare(b) && (no_path(a) || no_path(b)));
}

/// What a row of CppFacts::macro does to its name.
enum class MacroForm : std::uint8_t {
    /// `#define X`.
    object,
    /// `#define F(a)`: the name alone, with no `(` after it, is not the macro.
    function,
    /// `#undef X`.
    undefined,
    /// The first two inside an `#ifndef` of the name: nothing where it is one already.
    default_object,
    default_function,
    /// No name: a directive that may be any of these for every one, as the extractor
    /// cannot read it (`#include CONFIG_H`, `#include_next`).
    unread,
};

/// What a macro makes of a name at the start of an argument.
enum class MacroArgument : std::uint8_t {
    /// Itself, as an argument of a function is.
    itself,
    /// `::f`.
    global,
    /// Another name, a string, or one it declares: `_##f`, `o->f`, `#f`, `int f = 0`,
    /// `goto f`, `struct f`.
    other,
    /// Whatever the macros it hands it to make of it (CppHanded).
    handed,
};

/// Arguments CppFacts::macro_makes tells apart; the last stands for all after it.
inline constexpr std::uint32_t kMacroArguments = 16;

constexpr MacroArgument macro_argument(std::uint32_t makes, std::uint32_t index) noexcept {
    return static_cast<MacroArgument>(
        makes >> (2U * (index < kMacroArguments ? index : kMacroArguments - 1)) & 3U);
}

/// `#define NEXT(c, f) TAKE(c, f)`: a macro hands an argument whole to what may be
/// another one, and does nothing else with it.
struct CppHanded {
    /// Rows of CppFacts::macro, sorted, and which argument.
    std::vector<std::uint32_t> macro;
    std::vector<std::uint8_t> argument;
    /// `TAKE`, and which of its arguments.
    std::vector<StrRef> to;
    std::vector<std::uint8_t> index;
};

/// Names a macro may make others of: those that start an argument of `CALL(...)`.
struct CppGiven {
    /// Reference rows, sorted.
    std::vector<std::uint32_t> ref;
    /// `CALL`; `::CALL` for `::CALL(...)`.
    std::vector<StrRef> to;
    std::vector<std::uint8_t> index;
};

/// What C and C++ name lookup needs of a file beyond its definitions and references.
struct CppFacts {
    UsingDeclarations usings;
    HiddenNames hidden;
    /// Every `#define` (the include guard's excepted) and `#undef` of the file, and what
    /// may be one (MacroForm::unread), in order: the name, and where the directive ends.
    std::vector<StrRef> macro;
    std::vector<std::uint32_t> macro_at;
    std::vector<MacroForm> macro_form;
    /// The definition row of each, kNone for an `#undef`.
    std::vector<std::uint32_t> macro_def;
    /// What each makes of its arguments: macro_argument().
    std::vector<std::uint32_t> macro_makes;
    CppHanded handed;
    /// Every `#if`, `#elif` and `#else` branch, nested ones too, by where it
    /// begins; the include guard's excepted. Branches of one `#if` touch, and
    /// its `#endif` is in none.
    std::vector<Span> conditionals;
    /// A hash of what has to hold for each of them, as spelled: two `#if A` of
    /// one translation unit are both read, or neither.
    std::vector<std::uint32_t> condition;
    /// Definition rows of inline namespaces, sorted.
    std::vector<std::uint32_t> inline_namespaces;
    /// Argument-dependent lookup: (call reference row, a class-typed
    /// argument's type as spelled), sorted by row; `?` for an argument whose
    /// type the file does not show.
    std::vector<std::uint32_t> argument_call;
    std::vector<StrRef> argument_type;
    CppArity arity;
    CppGiven given;
    /// Rows of the `#include <...>`s among the imports, sorted; the others are
    /// quoted.
    std::vector<std::uint32_t> angled;
    /// `#pragma once` or an include guard: a second #include adds nothing.
    bool include_once = false;
};

/// CppFacts::condition of `#ifndef name`, as it can be spelled.
std::array<std::uint32_t, 3> cpp_unless_defined(std::string_view name);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_CPP_FACTS_HPP
