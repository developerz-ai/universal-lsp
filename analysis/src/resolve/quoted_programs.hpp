// A reference in a program that a string of its file quotes (FileFacts::quoted_at): what it
// means of its own program, and what it may mean outside.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_QUOTED_PROGRAMS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_QUOTED_PROGRAMS_HPP

#include "analysis/extract/file_facts.hpp"
#include "outcome.hpp"

#include <cstdint>

namespace ulsp::analysis::resolve {

class Lookup;

/// `def`, the scope of something in `program` (FileFacts::quoted_at): none, where it is around
/// the string that quotes the program, whose own names are at its top then.
std::uint32_t scope_in(const extract::FileFacts& facts, std::uint32_t def, std::uint32_t program);

/// The definition around reference `ref` whose names it sees: none, where that one is around
/// the string it is written in. `helper` in a `<<~RUBY` is no call of the method beside it.
std::uint32_t scope_of(const extract::FileFacts& facts, std::uint32_t ref);

class QuotedPrograms {
public:
    explicit QuotedPrograms(Lookup& lookup) : in_(lookup) {}

    /// `ref` is in a program of another language than its file, or in one of C++, which finds
    /// everything through what it includes: nothing outside the string is meant.
    bool closed(std::uint32_t ref) const;
    /// What such a one means.
    Outcome inside(std::uint32_t ref);
    /// Of what `ref` was found to mean, all that a type of its own program hides: `Order.new`
    /// beside `class Order` in one string is none of the program's `Order`.
    void hide(std::uint32_t ref, Outcome& o) const;

private:
    Lookup& in_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_QUOTED_PROGRAMS_HPP
