// The regions the directives of a C++ file make. They are matched line by line,
// as the preprocessor does, not by the syntax tree: one brace the branches of
// an `#if` open twice, and the tree ends the node at another `#endif`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_REGIONS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_REGIONS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {

class CppRegions {
public:
    /// An `#if`, `#ifdef` or `#ifndef` at byte `at` of `source`.
    void open(std::uint32_t at, std::string_view source);
    /// An `#elif` or `#else`: it ends one branch and opens the next.
    void next(std::uint32_t at, std::string_view source);
    void close(std::uint32_t at);

    /// Writes the branches, ascending; one the file never closes ends at `end`. A
    /// guard (`#ifndef X`, then `#define X`) is none: what it holds is read the
    /// first time, around a whole header or a part of one.
    void finish(CppFacts& facts, std::uint32_t end) const;

    /// The macro of a guard that nothing but comments precedes; empty: none.
    std::string_view guard() const { return guard_; }

    /// That guard is around everything but comments.
    bool read_once(std::string_view source) const;

private:
    struct Branch {
        Span span;
        std::uint32_t condition;
        bool guard;
    };

    std::vector<Branch> branches_;
    std::string_view guard_;
    std::vector<std::size_t> open_; // rows of branches_, innermost last
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_REGIONS_HPP
