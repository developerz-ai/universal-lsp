// What tree-sitter's error recovery comes to no end of, as TSX: 13 bytes of the 150 that a fuzzer
// found, which had taken 5 GB after ten minutes.
#ifndef ULSP_TESTS_ANALYSIS_ENDLESS_TEXT_HPP
#define ULSP_TESTS_ANALYSIS_ENDLESS_TEXT_HPP

#include <string>

namespace ulsp::analysis::test {

inline std::string endless_tsx() {
    return "{\"\"\"\"\"\"\":k:i\xf4";
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_ENDLESS_TEXT_HPP
