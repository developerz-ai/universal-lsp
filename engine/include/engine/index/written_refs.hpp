// The references of files by the name they write, for who asks about many symbols of one index: to
// go through a file for each of its definitions takes time with the square of its length.
#ifndef ULSP_ENGINE_INDEX_WRITTEN_REFS_HPP
#define ULSP_ENGINE_INDEX_WRITTEN_REFS_HPP

#include "analysis/support/strings.hpp"
#include "engine/index/index_snapshot.hpp"

#include <cstddef>
#include <cstdint>
#include <set>
#include <string_view>
#include <vector>

namespace ulsp::indexer {

/// Of one thread.
class WrittenRefs {
public:
    /// `snap` must outlive it.
    explicit WrittenRefs(const IndexSnapshot& snap) : snap_(snap) {}

    /// The references of `file`, no config, that write `name`, ascending: Ruby's `till.total = 1`
    /// writes `total=`. No label of an argument, which names a parameter. The first time a file is
    /// gone through; from the second on it is known by all its names.
    std::vector<std::uint32_t> of(std::uint32_t file, std::string_view name);

private:
    using Rows = std::vector<std::uint32_t>;
    using ByName = analysis::FlatMap<std::string_view, Rows>;

    /// The references it knows by name before it forgets them: 100 MiB.
    static constexpr std::size_t most_kept = std::size_t{1} << 22;

    const IndexSnapshot& snap_;
    std::set<std::uint32_t> once_; // asked about before, and not known by its names
    analysis::FlatMap<std::uint32_t, ByName> files_;
    std::size_t kept_ = 0;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_INDEX_WRITTEN_REFS_HPP
