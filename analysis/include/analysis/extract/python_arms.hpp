// The arms of the `if` and `try` statements at the top of a Python module. One arm of an `if` runs
// and the others do not, and so it is with the `except`s and the `else` of a `try`, whose first arm
// ran before any of them: what code in one finds by a name that another binds as well is told.
#ifndef ULSP_ANALYSIS_EXTRACT_PYTHON_ARMS_HPP
#define ULSP_ANALYSIS_EXTRACT_PYTHON_ARMS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/extract/python_names.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract {

/// The labels of FileFacts::literals for one, whose range is its statements: the first of an `if`,
/// its `elif`; the first of a `try`, its `except`; the `else` of either. None for what is in a
/// loop, which may run one and then the other, nor for a statement that binds nothing or imports
/// alone.
inline constexpr std::string_view kIfArm = "arm.if";
inline constexpr std::string_view kElseArm = "arm.else";
inline constexpr std::string_view kTryArm = "arm.try";
inline constexpr std::string_view kExceptArm = "arm.except";
/// What each has for a value: no name of a module is spelled so.
inline constexpr std::string_view kArm = "?arm";
bool is_arm(std::string_view label) noexcept;

class PythonArms {
public:
    PythonArms() = default;
    explicit PythonArms(const FileFacts& facts);

    bool empty() const noexcept { return arms_.empty(); }

    /// Whether place `at` is in one.
    bool around(std::uint32_t at) const { return inner(at) != kNone; }

    /// One place for all code that leave() says the same of, for any name, as of that at `at`;
    /// kNone where that is in no arm.
    std::uint32_t from(std::uint32_t at) const;

    /// Whether the code at the one place runs in no program in which that at the other does.
    bool apart(std::uint32_t one, std::uint32_t other) const;

    /// Leaves of `all`, the statements that bind a name, those that may have run where the code at
    /// `from` does, and says of which that is sure.
    void leave(std::vector<TopBinding>& all, std::uint32_t from) const;

    /// All that leave() may say of `all`, as in_order() has them, in an order, for the code at the
    /// places `from` and, in `by`, what each is called: other words where it says something else.
    std::string words(std::span<const TopBinding> all, std::span<const std::uint32_t> from,
                      std::span<const std::string> by) const;

private:
    struct Arm {
        Span span;
        std::uint32_t column = 0; // of its statements
        std::uint32_t statement = 0;
        std::uint32_t around = kNone; // the arm that it is in
        std::string_view label;
    };

    bool holds(std::uint32_t arm, std::uint32_t at) const {
        return arms_[arm].span.begin <= at && at < arms_[arm].span.end;
    }

    /// The innermost around `at`, else kNone.
    std::uint32_t inner(std::uint32_t at) const;
    /// The outermost around `at` that is not around `other`, else kNone.
    std::uint32_t parts(std::uint32_t at, std::uint32_t other) const;
    /// Whether an arm that `at` is in is the first of a `try`.
    bool tried(std::uint32_t at) const;
    /// Whether `by` runs whenever the arm that it is in does, if that comes to it.
    bool plain(const TopBinding& by) const;
    /// Whether `by` stands in the first arm of a `try`, in none further in, and the code at `at` in
    /// the `else`, which runs once that arm is at its end.
    bool done_before(const TopBinding& by, std::uint32_t at) const;

    std::vector<Arm> arms_; // in the order of the text
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_EXTRACT_PYTHON_ARMS_HPP
