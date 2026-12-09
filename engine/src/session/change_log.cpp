#include "engine/session/change_log.hpp"

#include <map>

namespace ulsp::session {

void ChangeLog::restart(std::uint64_t epoch) {
    entries_.clear();
    retained_ = 0;
    oldest_ = epoch;
    newest_ = epoch;
}

void ChangeLog::record(const indexer::SnapshotPtr& after) {
    if (!after || !after->status().pending.empty()) {
        return; // partial: the next complete snapshot is diffed against the last complete one
    }
    const std::uint64_t epoch = after->status().epoch;
    const indexer::SnapshotPtr before = std::exchange(last_complete_, after);
    if (!before || epoch < before->status().epoch) {
        const std::scoped_lock lock(mutex_);
        restart(epoch);
        return;
    }
    if (epoch == before->status().epoch) {
        return; // republished without a change
    }
    // The diff runs outside the lock: `since` callers never wait on it.
    auto deltas = std::make_shared<const std::vector<indexer::SymbolDelta>>(
        indexer::symbol_diff(*before, *after));
    const std::scoped_lock lock(mutex_);
    if (deltas->size() > max_deltas_) {
        restart(epoch); // one change bigger than the whole window: start over
        return;
    }
    newest_ = epoch;
    if (deltas->empty()) {
        return; // only moves: the epoch advances, nothing is retained
    }
    retained_ += deltas->size();
    entries_.push_back({epoch, std::move(deltas)});
    while (retained_ > max_deltas_ && !entries_.empty()) {
        retained_ -= entries_.front().deltas->size();
        oldest_ = entries_.front().to;
        entries_.pop_front();
    }
}

std::optional<std::vector<indexer::SymbolDelta>> ChangeLog::since(std::uint64_t epoch,
                                                                  std::uint64_t until) const {
    std::vector<std::shared_ptr<const std::vector<indexer::SymbolDelta>>> chosen;
    {
        const std::scoped_lock lock(mutex_);
        if (!oldest_ || epoch < *oldest_ || epoch > until) {
            return std::nullopt;
        }
        for (const Entry& e : entries_) {
            if (e.to > epoch && e.to <= until) {
                chosen.push_back(e.deltas);
            }
        }
    }
    // Merged outside the lock, by key in one pass: the first `before`, the
    // last `after` (entries are in epoch order); sorted once by compose.
    std::map<std::string, indexer::SymbolDelta> merged;
    for (const auto& deltas : chosen) {
        for (const auto& d : *deltas) {
            const auto [it, inserted] = merged.emplace(d.key, d);
            if (!inserted) {
                const auto before = it->second.before;
                it->second = d;
                it->second.before = before;
            }
        }
    }
    std::vector<indexer::SymbolDelta> all;
    all.reserve(merged.size());
    for (auto& [key, d] : merged) {
        all.push_back(std::move(d));
    }
    return indexer::compose(std::move(all), {});
}

std::optional<std::uint64_t> ChangeLog::oldest() const {
    const std::scoped_lock lock(mutex_);
    return oldest_;
}

} // namespace ulsp::session
