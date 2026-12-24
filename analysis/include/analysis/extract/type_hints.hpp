// How to read a Tier 3 receiver type hint (FileFacts Refs::receiver_type, Defs::type):
// what its text names, and the spellings that are no type's name.
#ifndef ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP
#define ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP

#include <cstdint>
#include <initializer_list>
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

/// The receiver of a Python `self.side` in a class that assigns it and has a base: the
/// `side` a base here declares, or the instance's own, and no other class's.
inline constexpr std::string_view kOwnAttribute = "?own";
/// The receiver of a keyword that runs a constructor from another one: `super(1)`, C#'s
/// `: base(1)`; `: this(1)`. How many arguments it gives follows, `?super/1`, unless a
/// spread one hides it.
inline constexpr std::string_view kBaseConstructor = "?super";
inline constexpr std::string_view kOwnConstructor = "?this";

/// Whether `receiver` is one of those two.
constexpr bool runs_constructor(std::string_view receiver) noexcept {
    return receiver.starts_with(kBaseConstructor) || receiver.starts_with(kOwnConstructor);
}

/// The receiver type of a member whose owner the type does not decide: a C++ `#if`
/// gives the value two, a Kotlin `T?` may take an extension instead.
inline constexpr std::string_view kUndecided = "?";
/// The `Defs::type` of a method that returns the object it is called on.
inline constexpr std::string_view kSelfType = "self";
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

/// The name in a hint, whatever stands in front of it.
constexpr std::string_view untagged(std::string_view hint) noexcept {
    for (const auto mark : {kFileType, kLocalType, kTag}) {
        hint.remove_prefix(hint.starts_with(mark) ? mark.size() : 0);
    }
    return hint;
}

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_TYPE_HINTS_HPP
