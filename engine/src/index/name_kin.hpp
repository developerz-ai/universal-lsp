// The members that an object has one of, whichever of its classes gives it, and no `overrides` edge
// says so: what a Python or PHP class gives anew (`RESULT = "yours"` below `RESULT = "files"`), and
// what the body of an enum's constant does (`RED { int size() { return 1; } }`). Code of the one
// class reads the other's by the one name, so a rename of either takes both.
#ifndef ULSP_ENGINE_SRC_INDEX_NAME_KIN_HPP
#define ULSP_ENGINE_SRC_INDEX_NAME_KIN_HPP

#include "engine/index/index_snapshot.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Those of one name.
class MembersOfKin {
public:
    /// `snap` must outlive it.
    MembersOfKin(const IndexSnapshot& snap, std::string_view name);

    /// Of the classes above that of `node` and below it, the nearest that has one in each line:
    /// proven bases alone. All of them, however many there are: a rename that misses one breaks it.
    std::vector<QueryEdge> of(std::uint32_t node) const;

    /// Whether a class above that of `node` has one. `override fun size()` in the body of an enum's
    /// constant has no edge that says what it overrides.
    bool stands_for_another(std::uint32_t node) const { return !in_line(node, true).empty(); }

private:
    using Rows = std::vector<analysis::index::Row>;

    /// of() in the classes above, or in those below.
    std::vector<QueryEdge> in_line(std::uint32_t node, bool up) const;
    /// The one of `type` that an object has instead of `member`, kNoIndex for none.
    std::uint32_t in(std::uint32_t type, analysis::index::Row member) const;
    std::vector<std::uint32_t> above(std::uint32_t type) const;
    std::vector<std::uint32_t> below(std::uint32_t type) const;

    const IndexSnapshot& snap_;
    analysis::FlatMap<std::uint32_t, Rows> members_; // by the class or constant they stand in
    /// The constants whose bodies have one, by their enum.
    analysis::FlatMap<std::uint32_t, std::vector<std::uint32_t>> constants_;
};

/// The enum of whose constant's body `row` is a member; kNoRow for any other.
analysis::index::Row enum_around(const analysis::index::SymbolTable& t, analysis::index::Row row);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_NAME_KIN_HPP
