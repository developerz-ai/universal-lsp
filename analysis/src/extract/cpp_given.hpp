// The names a C or C++ file gives to what may be a macro: CppFacts::given.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_GIVEN_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_GIVEN_HPP

#include "analysis/extract/file_facts.hpp"
#include "interner.hpp"

#include <tree_sitter/api.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

class CppGivenNames {
public:
    /// `f(a, b + 1, g(x))`: `a`, `b` and `g`, when a bare name is called.
    void call(TSNode node, std::string_view source);

    /// The word at byte `at` starts argument `index` of `to`.
    void add(std::uint32_t at, std::string_view to, std::uint8_t index) {
        words_.push_back({at, to, index});
    }

    /// Once no reference row comes or goes any more.
    void finish(FileFacts& facts, Interner& intern);

private:
    struct Word {
        std::uint32_t at;
        std::string_view to; // `f`, `::f`
        std::uint8_t index;
    };

    std::vector<Word> words_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_GIVEN_HPP
