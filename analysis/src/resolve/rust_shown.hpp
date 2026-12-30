// What the others can ask of a Rust file beside its definitions: which two texts of one say the
// same.
//
// The place of a line counts in Rust where a macro is meant: a `macro_rules!` below it alone, and
// in the modules declared below it. What a macro does with the items it is given decides whether
// they are there at all (RustHands). So it is told of each what stands above it, and of no line
// that an edit only moved past something else.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_RUST_SHOWN_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_RUST_SHOWN_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/support/strings.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

/// The macros of a file, by where they stand.
class RustMacrosAbove {
public:
    explicit RustMacrosAbove(const extract::FileFacts& facts);

    /// How many `macro_rules! name` begin before `at`, and modules that may show another one
    /// (`#[macro_use] mod`): the same number of two texts of a file is the same ones, as whoever
    /// asks is told when one of them comes, goes or trades places with another.
    std::size_t count(std::string_view name, std::uint32_t at) const;

private:
    FlatMap<std::string_view, std::vector<std::uint32_t>> named_;
    std::vector<std::uint32_t> modules_;
};

/// The calls of a file that are given items (FileFacts::given), each as a value for what says what
/// becomes of them: its macro, those above that this may be, and the call that it is an item of.
class RustGivenTo {
public:
    RustGivenTo(const extract::FileFacts& facts, const RustMacrosAbove& above);

    /// Of the innermost call around `at`; 0 where no macro is given what stands there.
    std::uint64_t at(std::uint32_t at) const;

    std::uint64_t call(std::uint32_t row) const { return calls_[row]; }

private:
    const extract::GivenItems& given_;
    std::vector<std::uint64_t> calls_;
};

/// reexports_of() a Rust file: a line for each `use`, for each module that a `#[path]` moves, for
/// each macro called where an item may stand, and, where it has macros, for these and its modules
/// in their order. Who asked for rust_uses_of() the file resolves again when they are others.
std::vector<std::string> rust_shown(StringPool& strings, const extract::FileFacts& facts);

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_RUST_SHOWN_HPP
