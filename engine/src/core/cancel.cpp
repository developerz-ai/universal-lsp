#include "engine/core/cancel.hpp"

#include <utility>

namespace ulsp::core {

// Stop is always requested after `mutex_` is released: a stop callback runs
// synchronously on the requesting thread, and may call back into this registry.

Generation FileGenerations::next_generation() {
    last_generation_ = Generation{last_generation_.value() + 1};
    return last_generation_;
}

JobTicket FileGenerations::begin(FileId file) {
    const std::scoped_lock lock(mutex_);
    auto [it, inserted] = entries_.try_emplace(file);
    if (inserted) {
        it->second.generation = next_generation();
    }
    return {file, it->second.generation, it->second.stop.get_token()};
}

Generation FileGenerations::supersede(FileId file) {
    std::stop_source stale;
    Generation next;
    {
        const std::scoped_lock lock(mutex_);
        Entry& e = entries_[file];
        stale = std::exchange(e.stop, std::stop_source{});
        e.generation = next_generation();
        next = e.generation;
    }
    stale.request_stop();
    return next;
}

void FileGenerations::retire(FileId file) {
    std::stop_source stale{std::nostopstate};
    {
        const std::scoped_lock lock(mutex_);
        const auto it = entries_.find(file);
        if (it == entries_.end()) {
            return;
        }
        stale = std::move(it->second.stop);
        entries_.erase(it);
    }
    stale.request_stop();
}

Generation FileGenerations::current(FileId file) const {
    const std::scoped_lock lock(mutex_);
    const auto it = entries_.find(file);
    return it == entries_.end() ? Generation{} : it->second.generation;
}

bool FileGenerations::is_current(const JobTicket& ticket) const {
    return current(ticket.file) == ticket.generation;
}

std::size_t FileGenerations::tracked() const {
    const std::scoped_lock lock(mutex_);
    return entries_.size();
}

} // namespace ulsp::core
