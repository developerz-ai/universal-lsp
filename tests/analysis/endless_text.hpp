// A text that no limit on a file's time gives the parser enough for, by a clock that a test holds
// (held_clock.hpp), as TSX. Until error recovery ended by itself, 13 bytes were
// (error_recovery_test.cpp).
#ifndef ULSP_TESTS_ANALYSIS_ENDLESS_TEXT_HPP
#define ULSP_TESTS_ANALYSIS_ENDLESS_TEXT_HPP

#include <cstddef>
#include <string>

namespace ulsp::analysis::test {

/// The parser looks at the clock some 500 times for the first 8 KiB, and 2,600 times for all of it:
/// each of its brackets and `<` can be read in two ways.
inline std::string endless_tsx() {
    std::string out;
    for (std::size_t i = 0; i < 8'000; ++i) {
        out += "(a<b,";
    }
    return out;
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_ENDLESS_TEXT_HPP
