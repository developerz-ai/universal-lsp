#include "engine/core/fair_queue.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::core::detail {

FairQueue::FairQueue(std::size_t cap) : cap_(cap) {
    if (cap == 0) {
        throw InvariantError("core::FairQueue", "a key may run no task at all (cap 0)",
                             "cap at half the pool's workers, at least 1");
    }
}

void FairQueue::push(std::string_view key, std::optional<std::uint32_t> serial, QueuedTask task) {
    auto found = keys_.find(key);
    if (found == keys_.end()) {
        found = keys_.emplace(std::string(key), Key{}).first;
    }
    if (found->second.waiting.empty()) {
        turns_.push_back(found);
    }
    found->second.waiting.push_back(Entry{serial, std::move(task)});
    ++waiting_;
}

std::deque<FairQueue::Entry>::iterator FairQueue::next_of(Key& key) const {
    if (key.running >= cap_) {
        return key.waiting.end();
    }
    return std::ranges::find_if(key.waiting, [&key](const Entry& entry) {
        return !entry.serial || !key.busy.contains(*entry.serial);
    });
}

std::optional<std::size_t> FairQueue::next_turn() const {
    for (std::size_t at = 0; at < turns_.size(); ++at) {
        Key& key = turns_[at]->second;
        if (next_of(key) != key.waiting.end()) {
            return at;
        }
    }
    return std::nullopt;
}

std::optional<FairQueue::Taken> FairQueue::pop() {
    const auto turn = next_turn();
    if (!turn) {
        return std::nullopt;
    }
    const Keys::iterator found = turns_[*turn];
    Key& key = found->second;
    const auto entry = next_of(key);
    Taken taken{std::move(entry->task), Ticket(found, entry->serial)};
    key.waiting.erase(entry);
    --waiting_;
    ++key.running;
    if (taken.ticket.serial_) {
        key.busy.insert(*taken.ticket.serial_);
    }
    // Served: to the back of the line, or out of it with nothing left queued.
    turns_.erase(turns_.begin() + static_cast<std::ptrdiff_t>(*turn));
    if (!key.waiting.empty()) {
        turns_.push_back(found);
    }
    return taken;
}

void FairQueue::done(const Ticket& ticket) {
    Key& key = ticket.key_->second;
    --key.running;
    if (ticket.serial_) {
        key.busy.erase(*ticket.serial_);
    }
    if (key.running == 0 && key.waiting.empty()) {
        keys_.erase(ticket.key_); // not in turns_: nothing of it is queued
    }
}

bool FairQueue::runnable() const {
    return next_turn().has_value();
}

std::deque<QueuedTask> FairQueue::take_all() {
    std::deque<QueuedTask> all;
    for (auto& [name, key] : keys_) {
        for (auto& entry : key.waiting) {
            all.push_back(std::move(entry.task));
        }
        key.waiting.clear();
    }
    turns_.clear();
    waiting_ = 0;
    std::erase_if(keys_, [](const auto& item) { return item.second.running == 0; });
    return all;
}

} // namespace ulsp::core::detail
