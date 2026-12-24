// The regions the directives of a C++ file make. They are matched line by line,
// as the preprocessor does, not by the syntax tree: one brace the branches of
// an `#if` open twice, and the tree ends the node at another `#endif`.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_REGIONS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_REGIONS_HPP

#include "analysis/extract/file_facts.hpp"

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// The macro of an include guard: `#ifndef X` and then `#define X`, with nothing but
/// comments before them and after the `#endif`; empty: `source` has none.
std::string_view include_guard(std::string_view source);

class CppRegions {
public:
    /// An `#if`, `#ifdef` or `#ifndef` at byte `at` of `source`. In a function's
    /// body none is a guard: the macro is a switch there.
    void open(std::uint32_t at, std::string_view source, bool in_body);

    /// A `#define` of `macro`: a later `#ifndef` of it guards nothing.
    void define(std::string_view macro) { defined_.insert(macro); }

    /// In some branch now, guards aside.
    bool in_branch() const { return open_.size() != guards_; }

    /// In an `#ifndef name`: what is defined there is a default.
    bool unless_defined(std::string_view name) const;
    /// An `#elif` or `#else`: it ends one branch and opens the next.
    void next(std::uint32_t at, std::string_view source);
    void close(std::uint32_t at);

    /// Writes the branches, ascending; one the file never closes ends at `end`. A
    /// guard (`#ifndef X`, then `#define X`) is none: what it holds is read the
    /// first time, around a whole header or a part of one.
    void finish(CppFacts& facts, std::uint32_t end) const;

    /// The first guard is around everything but comments.
    bool read_once(std::string_view source) const;

private:
    struct Branch {
        Span span;
        std::uint32_t condition;
        bool guard;
    };

    void enter(Branch branch);
    void leave(std::uint32_t at);

    std::vector<Branch> branches_;
    std::unordered_set<std::string_view> defined_;
    std::string_view guard_;
    std::vector<std::size_t> open_; // rows of branches_, innermost last
    std::size_t guards_ = 0;        // how many of them are guards
    /// How many of them have each condition.
    std::unordered_map<std::uint32_t, std::uint32_t> holding_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_REGIONS_HPP
