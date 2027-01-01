// What may run a method by the name of one that it overrides (NameUses::through): told of all the
// methods of one question together. Hundreds override one method, and who calls that is the same
// for each of them.
#ifndef ULSP_ENGINE_SRC_INDEX_THROUGH_BASES_HPP
#define ULSP_ENGINE_SRC_INDEX_THROUGH_BASES_HPP

#include "analysis/support/strings.hpp"
#include "engine/index/index_snapshot.hpp"
#include "engine/index/name_uses.hpp"
#include "index/shapes.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <vector>

namespace ulsp::indexer {

class ThroughBases {
public:
    ThroughBases(const IndexSnapshot& snap, const NameScan& scan, ScanTime& time)
        : snap_(snap), shapes_(snap, scan, time) {}

    /// Fills in what may run `node` by another name or by none: NameUses::overridden, by_shape,
    /// through, overrides_unseen and implicit. Not `complete` where the time was up before.
    void tell(std::uint32_t node, NameUses& out);

private:
    struct Users {
        std::size_t all = 0;
        analysis::FlatMap<std::uint32_t, std::size_t> by_symbol; // by its canonical node
    };

    const Users& users_of(const std::vector<std::uint32_t>& bases);

    const IndexSnapshot& snap_;
    Shapes shapes_;
    std::map<std::vector<std::uint32_t>, Users> users_; // by the overridden methods
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_THROUGH_BASES_HPP
