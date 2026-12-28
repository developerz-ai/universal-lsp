#include "index/syntax_ahead.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace ulsp::indexer {

ReadAhead* SyntaxAhead::before(std::uint32_t at, std::uint32_t file, std::size_t left) {
    if (readers_.threads() == 1) {
        return nullptr;
    }
    if (at >= looked_) {
        read(at, left);
    }
    current_.reset();
    if (const auto it = read_.find(file); it != read_.end()) {
        current_ = std::move(it->second);
        read_.erase(it);
    }
    return current_.get();
}

void SyntaxAhead::read(std::uint32_t at, std::size_t left) {
    std::vector<Next> files;
    std::size_t bytes = 0;
    for (looked_ = at; looked_ < end_ && files.size() < window_; ++looked_) {
        const auto next = next_(looked_);
        if (!next) {
            continue;
        }
        if (next->bytes > left - bytes) {
            break; // what the scan has left for it is known when the scan is there
        }
        bytes += next->bytes;
        files.push_back(*next);
    }
    looked_ = std::max(looked_, at + 1);
    // Few at first: a common name ends the scan after some of them.
    window_ = std::min(window_ * 2, readers_.threads() * 8);
    if (files.size() < 2) {
        return;
    }
    std::ranges::stable_sort(files, std::ranges::greater{}, &Next::bytes); // the last is waited for
    std::vector<std::unique_ptr<ReadAhead>> stores(files.size());
    readers_.each(files.size(),
                  [&](std::size_t i) { stores[i] = judge_.read_ahead(files[i].file); });
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (stores[i] != nullptr) {
            read_.emplace(files[i].file, std::move(stores[i]));
        }
    }
}

} // namespace ulsp::indexer
