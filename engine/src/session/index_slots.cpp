#include "engine/session/index_slots.hpp"

#include "engine/core/error.hpp"

namespace ulsp::session {

IndexSlots::IndexSlots(std::size_t count) : free_(count) {
    if (count == 0) {
        throw core::ConfigError("session::IndexSlots", "0 workspaces may index at a time",
                                "allow at least one");
    }
}

std::optional<IndexSlots::Slot> IndexSlots::take(const std::stop_token& stop,
                                                 std::chrono::steady_clock::time_point until) {
    std::unique_lock lock(mutex_);
    const std::uint64_t ticket = next_ticket_++;
    waiting_.insert(ticket);
    const bool mine = freed_.wait_until(lock, stop, until,
                                        [&] { return free_ > 0 && *waiting_.begin() == ticket; });
    waiting_.erase(ticket);
    freed_.notify_all(); // a later ticket may be first now
    if (!mine && stop.stop_requested()) {
        throw core::Cancelled("session::IndexSlots", "stopped while waiting to index",
                              "expected after a client cancel");
    }
    if (!mine) {
        return std::nullopt;
    }
    --free_;
    return Slot(*this);
}

std::optional<IndexSlots::Slot> IndexSlots::try_take() {
    const std::scoped_lock lock(mutex_);
    if (free_ == 0 || !waiting_.empty()) {
        return std::nullopt;
    }
    --free_;
    return Slot(*this);
}

std::size_t IndexSlots::waiting() const {
    const std::scoped_lock lock(mutex_);
    return waiting_.size();
}

void IndexSlots::give_back() noexcept {
    const std::scoped_lock lock(mutex_);
    ++free_;
    freed_.notify_all();
}

} // namespace ulsp::session
