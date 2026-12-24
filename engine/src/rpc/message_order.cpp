#include "engine/rpc/message_order.hpp"

#include <utility>

namespace ulsp::rpc::detail {

void MessageOrder::add(Job job) {
    job.ticket.arrival = ++arrivals_;
    if (job.ticket.shared == Shared::writes) {
        writes_.insert(writes_.end(), job.ticket.arrival);
    }
    if (ahead_) {
        held_.push_back(std::move(job));
    } else {
        admit(std::move(job));
    }
}

std::optional<MessageOrder::Job> MessageOrder::next() {
    if (ready_.empty()) {
        return std::nullopt;
    }
    std::optional<Job> job(std::move(ready_.front()));
    ready_.pop_front();
    return job;
}

void MessageOrder::done(const Ticket& ticket) {
    if (ticket.ahead) {
        ahead_ = false;
        while (!ahead_ && !held_.empty()) { // up to the next work ahead
            Job job = std::move(held_.front());
            held_.pop_front();
            admit(std::move(job));
        }
    }
    if (ticket.shared != Shared::writes) {
        return;
    }
    writes_.erase(ticket.arrival);
    while (!reads_.empty() && (writes_.empty() || reads_.begin()->first < *writes_.begin())) {
        Job job = std::move(reads_.begin()->second);
        reads_.erase(reads_.begin());
        const auto serial = job.serial;
        ready_.push_back(std::move(job));
        if (serial) {
            follow(*serial);
        }
    }
}

void MessageOrder::admit(Job job) {
    if (job.serial) {
        if (const auto behind = behind_.find(*job.serial); behind != behind_.end()) {
            behind->second.push_back(std::move(job));
            return;
        }
    }
    place(std::move(job));
}

void MessageOrder::place(Job job) {
    const std::uint64_t arrival = job.ticket.arrival;
    if (job.ticket.shared == Shared::reads && !writes_.empty() && *writes_.begin() < arrival) {
        if (job.serial) {
            behind_.try_emplace(*job.serial);
        }
        reads_.emplace(arrival, std::move(job));
        return;
    }
    ahead_ = ahead_ || job.ticket.ahead; // one of before it may only come now
    ready_.push_back(std::move(job));
}

void MessageOrder::follow(std::uint32_t serial) {
    const auto behind = behind_.find(serial);
    std::deque<Job> jobs = std::move(behind->second);
    behind_.erase(behind);
    while (!jobs.empty()) {
        Job job = std::move(jobs.front());
        jobs.pop_front();
        place(std::move(job));
        if (const auto again = behind_.find(serial); again != behind_.end()) {
            again->second = std::move(jobs); // it waits itself, and the rest behind it
            return;
        }
    }
}

} // namespace ulsp::rpc::detail
