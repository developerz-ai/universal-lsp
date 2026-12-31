// How many arguments calls pass and functions take (Arity): what tells the overloads of one
// name apart, in one class and over the classes it is built on. For C and C++ also a hash of
// what they take. Struct-of-arrays, as in file_facts.hpp.
#ifndef ULSP_ANALYSIS_EXTRACT_ARITY_HPP
#define ULSP_ANALYSIS_EXTRACT_ARITY_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

/// In Arity: a parameter list that takes any number of further arguments.
inline constexpr std::uint8_t kAnyArity = 255;
/// In Arity: an `#if` decides which parameters there are.
inline constexpr std::uint32_t kUnknownParameters = 0;

/// What else tells a declaration of a C or C++ function, or of a variable outside
/// functions, from another.
namespace cpp_shape {
/// Defined here, not only declared (`extern int x;`).
inline constexpr std::uint8_t body = 1;
/// C: `static`. A C++ one is Visibility::file.
inline constexpr std::uint8_t internal = 2;
} // namespace cpp_shape

/// Arity::shape of a function of C# or Kotlin.
namespace type_shape {
/// How many types it declares: 2 of `Get<T, U>`.
inline constexpr std::uint8_t count = (1U << 6U) - 1U;
/// C#: none of its parameters names one of them, so nothing but the call says what that is.
inline constexpr std::uint8_t written = 1U << 6U;
/// A constructor: the types that `Box<Int>()` writes are its class's.
inline constexpr std::uint8_t of_class = 1U << 7U;
} // namespace type_shape

/// In Refs::mixin of a call of C# or Kotlin: it writes types, as many as the bits below say.
inline constexpr std::uint8_t kTypesWritten = 1U << 7U;

/// Both hashes of an Arity row, the one of the bare names above: what Arity::types() gives.
using CppTypes = std::uint64_t;

/// How many arguments calls pass and functions take, in C, C++, Java, Kotlin, C# and Scala; in
/// Swift, whose calls say more by their labels, what functions take. A row the syntax does not
/// settle (a pack, an error between the parentheses) is absent: unknown.
/// Of several lists of arguments (`f(a)(b)`) the first counts, on both sides.
struct Arity {
    /// Call reference rows, sorted, and the arguments each passes.
    std::vector<std::uint32_t> call;
    std::vector<std::uint8_t> passed;
    /// Function and method definition rows, and those of variables outside
    /// functions and classes (called through, they take anything), sorted, and the
    /// arguments each needs and takes; `most` is kAnyArity for `...` and parameter
    /// packs. A component of a Java record has one too: what its accessor takes.
    std::vector<std::uint32_t> function;
    std::vector<std::uint8_t> least;
    std::vector<std::uint8_t> most;
    /// C and C++, this and the next; absent for the others.
    /// A hash of the parameter types as spelled, and of a member's `const`, `&`
    /// and a template's head (no parameter names) and result: two functions of one name with other
    /// ones are overloads, or one spelled two ways: cpp_alike() tells.
    std::vector<std::uint32_t> parameters;
    /// The same without the path in front of each type's name; 0 where none has one, as in
    /// nearly every row: one byte in the cache.
    std::vector<std::uint32_t> bare;
    /// C and C++: cpp_shape bits. C# and Kotlin: those of type_shape; absent where all are 0.
    std::vector<std::uint8_t> shape;

    /// How many arguments the call at reference row `ref` passes; nullopt where it is not told.
    std::optional<std::uint8_t> passes(std::uint32_t ref) const {
        const auto at = std::ranges::lower_bound(call, ref);
        return at != call.end() && *at == ref
                   ? std::optional(passed[static_cast<std::size_t>(at - call.begin())])
                   : std::nullopt;
    }

    /// What tells function `row` from its overloads: kUnknownParameters, or both hashes. Each has
    /// all its bits: 300 overloads of one name are 45 000 pairs, of which 16 bits took two for one.
    CppTypes types(std::size_t row) const {
        if (parameters.empty()) {
            return kUnknownParameters;
        }
        const auto spelled = parameters[row];
        const auto names = bare[row] == 0 ? spelled : bare[row];
        return CppTypes{names} << 32U | spelled;
    }
};

/// The Arity::types() of a function that takes nothing: `void f(void)` in C, `void f()` in C++.
CppTypes cpp_no_parameters() noexcept;

/// The languages whose overloads are told apart by these counts alone (resolve/overloads.hpp).
constexpr bool counts_arguments(std::string_view language) noexcept {
    return language == "java" || language == "kotlin" || language == "csharp" ||
           language == "scala";
}

/// Those of them where a call may write the types that a function declares, all or none.
constexpr bool counts_types(std::string_view language) noexcept {
    return language == "csharp" || language == "kotlin";
}

/// Of an Arity::types() the half that leaves out the path in front of each type's name:
/// equal for `Row`, `shop::Row` and `bank::Row`.
constexpr std::uint32_t cpp_bare(CppTypes types) noexcept {
    return static_cast<std::uint32_t>(types >> 32U);
}

/// Whether two Arity::types() may be one written two ways: the names are the same, and
/// one side has no path in front of any. `shop::Row` and `bank::Row` are two types.
constexpr bool cpp_alike(CppTypes a, CppTypes b) noexcept {
    const auto no_path = [](CppTypes t) { return cpp_bare(t) == static_cast<std::uint32_t>(t); };
    return a == b || (cpp_bare(a) == cpp_bare(b) && (no_path(a) || no_path(b)));
}

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_ARITY_HPP
