// The types a TypeScript function takes, place by place, and what several of them are together
// (typescript_signatures.hpp has how they are spelled).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_PARAMETER_LIST_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_PARAMETER_LIST_HPP

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// One of `said`, each a type spelled so, empty for one that is not told; that is not told where
/// one of them is not.
std::string one_of(std::span<const std::string> said);

/// What a function takes.
struct ParameterList {
    std::vector<std::string> places;
    /// It takes any number more, each an element of `rest`.
    bool more = false;
    std::string rest;

    /// One more, `said`; `any`: any number of them, and that is the list.
    void add(std::string said, bool any);

    /// Place `at` as one_of() reads it; nullopt: there is none.
    std::optional<std::string> place(std::size_t at) const;

    /// `Deps,,...Array<Rule>`; empty where nothing is told.
    std::string text() const;
};

/// What several signatures take: in each place what any of them does.
ParameterList merged(const std::vector<ParameterList>& all);

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_PARAMETER_LIST_HPP
