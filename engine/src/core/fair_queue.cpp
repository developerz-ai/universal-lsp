#include "engine/core/fair_queue.hpp"

#include "engine/core/error.hpp"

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
    Key& to = found->second;
    if (to.waiting == 0) {
        to.turn = ++last_; // the back of the line
    }
    ++to.waiting;
    ++waiting_;
    Entry entry{++last_, serial, std::move(task)};
    if (serial) {
        const auto [behind, first] = to.serials.try_emplace(*serial);
        if (!first) {
            behind->second.push_back(std::move(entry));
            return;
        }
    }
    to.ready.emplace(entry.arrival, std::move(entry));
    place(found);
}

std::optional<FairQueue::Taken> FairQueue::pop() {
    if (line_.empty()) {
        return std::nullopt;
    }
    const Keys::iterator found = line_.begin()->second;
    line_.erase(line_.begin());
    Key& key = found->second;
    const auto first = key.ready.begin();
    ++looked_at_;
    Taken taken{std::move(first->second.task), Ticket(found, first->second.serial)};
    key.ready.erase(first);
    --key.waiting;
    --waiting_;
    ++key.running;
    key.turn = ++last_; // served: to the back of the line
    place(found);
    return taken;
}

void FairQueue::done(const Ticket& ticket) {
    Key& key = ticket.key_->second;
    --key.running;
    if (ticket.serial_) {
        const auto behind = key.serials.find(*ticket.serial_);
        if (behind->second.empty()) {
            key.serials.erase(behind);
        } else {
            Entry& next = behind->second.front();
            ++looked_at_;
            key.ready.emplace(next.arrival, std::move(next));
            behind->second.pop_front();
        }
    }
    if (key.running == 0 && key.waiting == 0) {
        keys_.erase(ticket.key_); // not in line_: nothing of it is queued
        return;
    }
    place(ticket.key_);
}

void FairQueue::place(Keys::iterator key) {
    const Key& at = key->second;
    if (at.running < cap_ && !at.ready.empty()) {
        line_.try_emplace(at.turn, key);
    } else {
        line_.erase(at.turn);
    }
}

std::deque<QueuedTask> FairQueue::take_all() {
    std::deque<QueuedTask> all;
    for (auto& [name, key] : keys_) {
        for (auto& [arrival, entry] : key.ready) {
            all.push_back(std::move(entry.task));
            if (entry.serial) {
                // The first of its serial was queued, not running: the serial is free after.
                const auto behind = key.serials.find(*entry.serial);
                for (auto& later : behind->second) {
                    all.push_back(std::move(later.task));
                }
                key.serials.erase(behind);
            }
        }
        key.ready.clear();
        for (auto& [serial, behind] : key.serials) { // each has a running task
            for (auto& entry : behind) {
                all.push_back(std::move(entry.task));
            }
            behind.clear();
        }
        key.waiting = 0;
    }
    line_.clear();
    waiting_ = 0;
    std::erase_if(keys_, [](const auto& item) { return item.second.running == 0; });
    return all;
}

} // namespace ulsp::core::detail
