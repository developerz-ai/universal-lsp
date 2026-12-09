#include "analysis/support/strings.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <cstring>
#include <limits>
#include <utility>

namespace ulsp::analysis {

Sid StringPool::intern(std::string_view s) {
    if (const auto it = ids_.find(s); it != ids_.end()) {
        return *it;
    }
    if (strings_.size() > std::numeric_limits<Sid>::max() ||
        s.size() == std::numeric_limits<std::size_t>::max()) {
        throw core::InvariantError("analysis::StringPool::intern", "string pool capacity exceeded",
                                   "use a smaller pool or a shorter string");
    }
    const auto id = static_cast<Sid>(strings_.size());
    const auto bytes = s.size() + 1;
    if (bytes > remaining_) {
        const auto capacity = std::max(slab_size_, bytes);
        auto slab = std::make_unique_for_overwrite<char[]>(capacity);
        slabs_.push_back(std::move(slab));
        next_ = slabs_.back().get();
        remaining_ = capacity;
        constexpr std::size_t max_slab_size = std::size_t{64} * 1024;
        slab_size_ = std::min(slab_size_ * 2, max_slab_size);
    }
    if (!s.empty()) {
        std::memcpy(next_, s.data(), s.size());
    }
    next_[s.size()] = '\0';
    strings_.emplace_back(next_, s.size());
    try {
        ids_.emplace(id);
    } catch (...) {
        strings_.pop_back();
        throw;
    }
    next_ += bytes;
    remaining_ -= bytes;
    return id;
}

std::optional<Sid> StringPool::find(std::string_view s) const {
    if (const auto it = ids_.find(s); it != ids_.end()) {
        return *it;
    }
    return std::nullopt;
}

std::string_view StringPool::str(Sid id) const {
    if (id >= strings_.size()) {
        throw core::InvariantError("analysis::StringPool::str",
                                   "string id " + std::to_string(id) +
                                       " was never issued (pool has " +
                                       std::to_string(strings_.size()) + ")",
                                   "ids come from this pool's intern(); do not mix pools");
    }
    return strings_[id];
}

} // namespace ulsp::analysis
