// What binds a name at the top of a Python module. Its statements run in their order and each binds
// the name again, an `import *` too where its module has it: what the name means is told by the
// ones that can be the last to do so (resolve/python_bound.hpp goes through them).
#ifndef ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP
#define ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract {

/// A statement that binds a name at the top of a module.
struct TopBinding {
    enum class By : std::uint8_t {
        definition, // a function or a class
        /// A value that the module's own variable of the name is given.
        variable,
        /// One of which no definition stands here (kGivenValue): `if fast: run = other`.
        value,
        /// The file of a package that is called so, from the first import that runs it on: Python
        /// sets it before the names of that statement (resolve/python_bound.cpp).
        file,
        import,
        package, // `import shop.tills` binds `shop`
        star,
    };

    By by = By::definition;
    std::uint32_t row = kNone;  // of FileFacts::defs or imports
    std::uint32_t name = kNone; // of an import: the place in Imports::bound_names
    /// Where the statement ends. 0: `limit: int` says what the name is for and binds nothing.
    /// kNone: in a function that says `global run`, which may run at any time.
    std::uint32_t end = kNone;
    /// It runs whatever else does. An indented one may not: `except ImportError:`.
    bool sure = false;
    /// Where it begins, or for a value the name. `column`: kNone where the statement does more than
    /// bind the name, as an assignment may.
    std::uint32_t begin = 0;
    std::uint32_t column = kNone;

    bool operator==(const TopBinding&) const = default;
};

TopBinding bound_by_definition(const FileFacts& facts, std::uint32_t def);
/// By import `row`, whose name in Imports::bound_names is at `name`.
TopBinding bound_by_import(const FileFacts& facts, std::uint32_t row, std::uint32_t name);
/// Whether that name is one of the module, and not a function's own.
bool bound_at_top(const FileFacts& facts, std::uint32_t name);
/// What it binds: `shop` for `import shop.tills`.
std::string_view bound_name(const FileFacts& facts, std::uint32_t name);
/// Import `row` runs when the module is read, not when a function of it is called.
bool runs_with_module(const FileFacts& facts, std::uint32_t row);

void in_order(std::vector<TopBinding>& bindings);

/// Whether `all`, the bindings of a name, are functions and classes alone, or a variable's values:
/// the definitions say then all that there is to it.
bool of_one_sort(const std::vector<TopBinding>& all);

/// The labels of FileFacts::literals that say something of a module's names
/// (extract/python_values.hpp): one in `__all__`, one that is given a value, one that is only given
/// a type.
inline constexpr std::string_view kListedName = "exported";
inline constexpr std::string_view kGivenValue = "assigned";
inline constexpr std::string_view kOnlyTyped = "declared";
/// Of a name in an annotation that Python looks up where it stands (kReadThere), between two
/// statements that bind the name: it finds the one above before Python 3.14, and the last from then
/// on. Of all between the same two the first is said.
inline constexpr std::string_view kReadBetween = "read.between";
/// What a kGivenValue is where a function gives it, by `global run`.
inline constexpr std::string_view kGivenLater = "assigned.later";
/// Not of the module: code of a class's body that does not see the names the body binds, in a
/// `lambda` or a comprehension (extract/past_class.hpp). None is in another. All have one value,
/// which no name is spelled as.
inline constexpr std::string_view kPastClass = "past.class";
inline constexpr std::string_view kInClassBody = "?class";
bool says_of_a_module(std::string_view label) noexcept;
/// kGivenValue or kGivenLater.
bool gives_a_value(std::string_view label) noexcept;

/// What Refs::mixin has of a name in an annotation, a type or a value read (`Till | None`). Python
/// 3.13 and those before look it up where it stands, from 3.14 on it is once somebody asks for it;
/// kReadLate: always, by `from __future__ import annotations`, in a `type` statement or in quotes.
inline constexpr std::uint8_t kReadThere = 1U << 5U;
inline constexpr std::uint8_t kReadLate = 1U << 6U;

/// Which Python looks reference `ref` of the file at `path` up where it stands, and which once the
/// module is there. No Python runs a stub, and who reads one has all of it.
enum class Annotation : std::uint8_t {
    none,   // it is in no annotation
    either, // the first up to 3.13, the second from 3.14 on
    late,   // the second, in each
};

Annotation annotation(const FileFacts& facts, std::uint32_t ref, std::string_view path);

/// What is kReadBetween of a file with all its references, in their order.
struct ReadBetween {
    StrRef name;
    Range at;
};

std::vector<ReadBetween> read_between(const FileFacts& facts);

/// `reads`: where a name is kReadBetween, `all` that binds it in order. The end of the last above
/// each, once.
std::vector<std::uint32_t> bound_above(std::span<const std::uint32_t> reads,
                                       const std::vector<TopBinding>& all);

/// A variable: each value it is given is its own (TopBinding::By::value).
bool keeps_its_values(DefKind kind) noexcept;
/// By FileFacts::literals row `value`, which gives_a_value(); `def`: the variable of that name that
/// the module defines, or kNone.
TopBinding bound_by_value(const FileFacts& facts, std::uint32_t value, std::uint32_t def);

/// What the `__all__` of a module says of a name.
enum class Listed : std::uint8_t {
    nothing, // there is none
    untold,  // more than one plain list of names
    yes,
    no,
};

/// Whether `all`, the bindings of `__all__`, are one plain list: its names are the kListedName of
/// the file.
bool plainly_listed(const std::vector<TopBinding>& all);

/// The statements that bind the names at the top of a Python module, gone through once.
class TopNames {
public:
    explicit TopNames(const FileFacts& facts);

    /// All that may bind `name`, each `import *` too, in their order.
    std::vector<TopBinding> of(std::string_view name) const;

    struct Named {
        std::string_view name; // into the facts
        TopBinding by;
    };

    /// By name, and in their order.
    const std::vector<Named>& all() const noexcept { return named_; }

    const std::vector<TopBinding>& stars() const noexcept { return stars_; }

    Listed lists(std::string_view name) const;

    /// All that a plain `__all__` lists, sorted; empty without one.
    std::span<const std::string_view> listed() const;

private:
    std::vector<Named> named_;
    std::vector<TopBinding> stars_;
    std::optional<std::vector<std::string_view>> listed_; // sorted
    bool has_list_ = false;
};

/// Whether more than one statement binds `name`, and not all are definitions of one sort. False in
/// another language.
bool bound_by_others_too(const FileFacts& facts, std::string_view name);

/// By which place of the module the code at `at`, in definition `enclosing`, finds its names bound:
/// kNone, all of it, for the body of a function, which runs once the module is read.
std::uint32_t runs_at(const FileFacts& facts, std::uint32_t at, std::uint32_t enclosing);

/// The class or function in whose body the code at `at`, in definition `enclosing`, looks its names
/// up; kNone: the module. What the head of a function or a class has, a default, an annotation, a
/// base, is read around it. Of code that is kPastClass it is the class all the same, unseen.
std::uint32_t read_in(const FileFacts& facts, std::uint32_t at, std::uint32_t enclosing);

/// The same where that is a class whose names the code sees bare, else kNone.
std::uint32_t class_seen_from(const FileFacts& facts, std::uint32_t at, std::uint32_t enclosing);

/// Each name that not one statement alone binds, a star above it counted, or one that may not run,
/// by name, with those that can be the last in words: where these are the same in two versions of a
/// file, so is what it has by the name, as far as the file says it. Also whether a star stands
/// above them and whether an annotation is kReadBetween, but not what else does: who reads that
/// asks for the order of the statements (PythonModules::bindings_at).
std::vector<std::pair<std::string_view, std::string>> names_bound_again(const FileFacts& facts,
                                                                        const TopNames& names);

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_PYTHON_NAMES_HPP
