// The definitions that have to be called the same: a method, what it overrides, and what overrides
// any of those (`overrides` edges). One of them renamed alone does not compile, or runs another.
//
// A rename takes the whole family, and cannot where a base that is not indexed may declare the
// method too: a library calls it by the name it has there.
#ifndef ULSP_ENGINE_INDEX_NAME_FAMILY_HPP
#define ULSP_ENGINE_INDEX_NAME_FAMILY_HPP

#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace ulsp::indexer {

struct NameFamily {
    /// The one asked about, then those of its name that proven overrides link to it, near before
    /// far. One node for a C/C++ function's declarations.
    std::vector<std::uint32_t> nodes;
    /// Those and their other definitions in the same scope (symbol_parts.hpp), ascending: a
    /// reference that can mean several of these means the name all the same.
    std::vector<std::uint32_t> together;

    /// A method that something outside the index may declare as well.
    struct Outside {
        std::uint32_t node = 0;
        std::string base; // as its type names it; "" where nothing is named
        /// The method says itself that it overrides one, and none is indexed. Else it may.
        bool said = false;
    };

    std::vector<Outside> outside; // by the order of `nodes`
};

/// The family of `node`, a dense symbol node.
NameFamily name_family(const IndexSnapshot& snap, std::uint32_t node, const NameScan& scan);

/// What each of the family is asked for, as one symbol's: a place is told once, and what is proven
/// of one of them is of all.
NameUses family_uses(const IndexSnapshot& snap, const NameFamily& family, const NameScan& scan);

/// The reference sites of the family (settled_sites), one a place: certain where it can mean
/// nothing but one of them.
std::vector<ReferenceSite> family_sites(const IndexSnapshot& snap, const NameFamily& family,
                                        const NameScan& scan);

/// Where another language uses any of the family by a name made from its own (accessor_sites), one
/// a place: each is wrong once they have another name.
std::vector<ReferenceSite> family_accessors(const IndexSnapshot& snap, const NameFamily& family);

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_NAME_FAMILY_HPP
