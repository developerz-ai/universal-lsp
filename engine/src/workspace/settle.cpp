#include "engine/workspace/settle.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::workspace {

Epoch EpochLog::commit(std::vector<std::string> changed) {
    if (changed.empty()) {
        return current_;
    }
    current_ = Epoch(current_.value() + 1);
    log_.push_back(std::move(changed));
    if (log_.size() > retained) {
        log_.pop_front();
    }
    return current_;
}

SettleResult EpochLog::since(Epoch since) const {
    if (since > current_) {
        throw core::ProtocolError("workspace::settle",
                                  "epoch " + std::to_string(since.value()) +
                                      " is ahead of the workspace's epoch " +
                                      std::to_string(current_.value()),
                                  "pass an epoch a previous settle returned, or omit it");
    }
    SettleResult result{current_, {}, true};
    const std::uint64_t wanted = current_.value() - since.value();
    if (wanted > log_.size()) {
        result.complete = false;
        return result;
    }
    for (auto it = log_.end() - static_cast<std::ptrdiff_t>(wanted); it != log_.end(); ++it) {
        result.changed.insert(result.changed.end(), it->begin(), it->end());
    }
    std::sort(result.changed.begin(), result.changed.end());
    result.changed.erase(std::unique(result.changed.begin(), result.changed.end()),
                         result.changed.end());
    return result;
}

} // namespace ulsp::workspace
