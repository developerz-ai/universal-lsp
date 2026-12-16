#include "engine/session/change_log.hpp"

#include <algorithm>
#include <map>

namespace ulsp::session {

namespace {

std::size_t cost(const std::vector<indexer::SymbolDelta>& deltas) {
    return std::max<std::size_t>(deltas.size(), 1);
}

} // namespace

void ChangeLog::restart(std::uint64_t epoch) {
    entries_.clear();
    retained_ = 0;
    oldest_ = epoch;
}

void ChangeLog::clear() {
    last_complete_.reset();
    const std::scoped_lock lock(mutex_);
    std::deque<Entry>().swap(entries_);
    retained_ = 0;
    oldest_.reset();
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
    // The diff runs outside the lock: `since` callers never wait on it. Moves
    // are kept so a composed answer has each definition's current line.
    std::vector<indexer::SymbolDelta> diff;
    try {
        diff = indexer::symbol_diff(*before, *after, indexer::Moves::keep);
    } catch (...) {
        // An epoch missing from the middle would be silently left out of later answers.
        const std::scoped_lock lock(mutex_);
        restart(epoch);
        throw;
    }
    // An epoch with no definition change (most saves of a long session) shares
    // one empty list: its entry is an epoch number, not an allocation.
    static const auto no_change = std::make_shared<const std::vector<indexer::SymbolDelta>>();
    auto deltas = diff.empty()
                      ? no_change
                      : std::make_shared<const std::vector<indexer::SymbolDelta>>(std::move(diff));
    const std::scoped_lock lock(mutex_);
    if (deltas->size() > max_deltas_) {
        restart(epoch); // one change bigger than the whole window: start over
        return;
    }
    // Every complete epoch gets an entry (an endpoint `since` may name); an
    // empty one still costs one unit of the budget, so they cannot pile up.
    retained_ += cost(*deltas);
    entries_.push_back({epoch, std::move(deltas)});
    while (retained_ > max_deltas_ && !entries_.empty()) {
        retained_ -= cost(*entries_.front().deltas);
        oldest_ = entries_.front().to;
        entries_.pop_front();
    }
}

std::optional<std::vector<indexer::SymbolDelta>> ChangeLog::since(std::uint64_t epoch,
                                                                  std::uint64_t until) const {
    std::vector<std::shared_ptr<const std::vector<indexer::SymbolDelta>>> chosen;
    {
        const std::scoped_lock lock(mutex_);
        // Both ends must be complete epochs this log recorded: a partial
        // snapshot's changes are integrated into the next complete entry.
        const auto recorded = [&](std::uint64_t e) {
            return e == *oldest_ || std::any_of(entries_.begin(), entries_.end(),
                                                [&](const Entry& x) { return x.to == e; });
        };
        if (!oldest_ || epoch > until || !recorded(epoch) || !recorded(until)) {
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
    auto composed = indexer::compose(std::move(all), {});
    std::erase_if(composed, [](const indexer::SymbolDelta& d) { return !d.change(); }); // moves
    return composed;
}

std::optional<std::uint64_t> ChangeLog::oldest() const {
    const std::scoped_lock lock(mutex_);
    return oldest_;
}

} // namespace ulsp::session
