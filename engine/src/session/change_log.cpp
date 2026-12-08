#include "engine/session/change_log.hpp"

namespace ulsp::session {
namespace {

bool complete(const indexer::IndexSnapshot& snap) {
    return snap.status().pending.empty();
}

} // namespace

void ChangeLog::restart(std::uint64_t epoch) {
    entries_.clear();
    retained_ = 0;
    oldest_ = epoch;
    newest_ = epoch;
}

void ChangeLog::record(const indexer::IndexSnapshot* before, const indexer::IndexSnapshot& after) {
    const std::uint64_t epoch = after.status().epoch;
    if (!complete(after)) {
        const std::scoped_lock lock(mutex_);
        oldest_.reset(); // nothing answers until the index is whole again
        entries_.clear();
        retained_ = 0;
        return;
    }
    {
        const std::scoped_lock lock(mutex_);
        if (before == nullptr || !complete(*before) || !oldest_ ||
            before->status().epoch != newest_ || epoch < newest_) {
            restart(epoch);
            return;
        }
        if (epoch == newest_) {
            return; // republished without a change
        }
    }
    // The diff runs outside the lock: `since` callers never wait on it.
    auto deltas = indexer::symbol_diff(*before, after);
    const std::scoped_lock lock(mutex_);
    if (newest_ != before->status().epoch) {
        return; // a concurrent record moved on; only the host thread records
    }
    if (deltas.size() > max_deltas_) {
        restart(epoch); // one change bigger than the whole window: start over
        return;
    }
    retained_ += deltas.size();
    entries_.push_back({epoch, std::move(deltas)});
    newest_ = epoch;
    while (retained_ > max_deltas_ && !entries_.empty()) {
        retained_ -= entries_.front().deltas.size();
        oldest_ = entries_.front().to;
        entries_.pop_front();
    }
}

std::optional<std::vector<indexer::SymbolDelta>> ChangeLog::since(std::uint64_t epoch) const {
    const std::scoped_lock lock(mutex_);
    if (!oldest_ || epoch < *oldest_ || epoch > newest_) {
        return std::nullopt;
    }
    std::vector<indexer::SymbolDelta> out;
    for (const Entry& e : entries_) {
        if (e.to > epoch) {
            out = indexer::compose(std::move(out), e.deltas);
        }
    }
    return out;
}

std::optional<std::uint64_t> ChangeLog::oldest() const {
    const std::scoped_lock lock(mutex_);
    return oldest_;
}

} // namespace ulsp::session
