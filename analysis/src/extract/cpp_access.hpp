// Who may name a member of a C++ class: what the `private:` above it says, and
// without one what `class` and `struct` start with.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_ACCESS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_ACCESS_HPP

#include "analysis/extract/rules.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Reads each class body once. Borrows `source`.
class CppAccess {
public:
    explicit CppAccess(std::string_view source) : source_(source) {}

    /// Of the declaration `member`; unspecified when no class body holds it.
    Visibility of(TSNode member);

private:
    /// Where each part of a body starts, ascending, and what it says.
    using Sections = std::vector<std::pair<std::uint32_t, Visibility>>;

    Sections read(TSNode body) const;
    /// The class body `member` is declared in; null in none.
    TSNode body_around(TSNode member);

    std::string_view source_;
    std::unordered_map<const void*, Sections> bodies_; // by node id
    /// body_around() of what stands in each node asked through: of a thousand namespaces in
    /// one another, each asks its own two nodes alone.
    std::unordered_map<const void*, TSNode> around_;
};

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_ACCESS_HPP
