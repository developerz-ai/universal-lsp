// The files a scan for names did not read, or not to their end (NameUses::unread). When the time
// runs out they are the same for every symbol asked about, so they are listed once: 10,000 methods
// and 10,000 files left were 100 million entries, a minute and 4 GB after the deadline.
#ifndef ULSP_ENGINE_SRC_INDEX_SCAN_MISSES_HPP
#define ULSP_ENGINE_SRC_INDEX_SCAN_MISSES_HPP

#include "engine/index/name_uses.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <vector>

namespace ulsp::indexer {

class ScanMisses {
public:
    struct Files {
        std::set<std::uint32_t> late; // the time ran out before
        std::set<std::uint32_t> left; // ParseBudget
    };

    /// The time ran out before `file` was read, whoever asks. In the order of the files.
    void late(std::uint32_t file) { late_.push_back(file); }

    /// The budget did not reach to what `file` has of `symbol`.
    void left(std::size_t symbol, std::uint32_t file) { own_[symbol].left.insert(file); }

    /// The same for `symbol` alone.
    void add(std::size_t symbol, const Files& files);

    /// Adds to NameUses::complete, unread and left of `symbol`, but for one with `more`: another
    /// pass may have left files too.
    void tell(std::size_t symbol, NameUses& uses) const;

private:
    std::vector<std::uint32_t> late_;
    std::map<std::size_t, Files> own_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SCAN_MISSES_HPP
