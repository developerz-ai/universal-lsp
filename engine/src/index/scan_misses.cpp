#include "index/scan_misses.hpp"

#include <algorithm>

namespace ulsp::indexer {

void ScanMisses::add(std::size_t symbol, const Files& files) {
    if (files.late.empty() && files.left.empty()) {
        return;
    }
    Files& own = own_[symbol];
    own.late.insert(files.late.begin(), files.late.end());
    own.left.insert(files.left.begin(), files.left.end());
}

void ScanMisses::tell(std::size_t symbol, NameUses& uses) const {
    if (uses.more) {
        return;
    }
    std::size_t missed = late_.size();
    bool passed = !late_.empty();
    if (const auto it = own_.find(symbol); it != own_.end()) {
        auto files = it->second.left;
        passed = passed || !it->second.late.empty();
        files.insert(it->second.late.begin(), it->second.late.end());
        missed += static_cast<std::size_t>(std::ranges::count_if(
            files, [&](std::uint32_t file) { return !std::ranges::binary_search(late_, file); }));
    }
    if (missed != 0) {
        uses.left = !passed && (uses.unread == 0 || uses.left);
        uses.complete = false;
        uses.unread += missed;
    }
}

} // namespace ulsp::indexer
