// How to read a Tier 3 receiver type hint (FileFacts Refs::receiver_type, Defs::type):
// what its text names, and the spellings that are no type's name.
#ifndef ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP
#define ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP

#include <cstdint>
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

/// The step of a member path that is the class itself, not an instance.
inline constexpr std::string_view kClassItself = ".";
/// The receiver of a Java `case NAME:` when the type switched over is not told: NAME is
/// a member of some enum, or a constant in view.
inline constexpr std::string_view kCaseLabel = "?case";
/// The receiver type of a member whose owner the type does not decide: a C++ `#if`
/// gives the value two, a Kotlin `T?` may take an extension instead.
inline constexpr std::string_view kUndecided = "?";
/// The `Defs::type` of a method that returns the object it is called on.
inline constexpr std::string_view kSelfType = "self";

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP
