#include "analysis/support/strings.hpp"

#include "engine/core/error.hpp"

namespace ulsp::analysis {

Sid StringPool::intern(std::string_view s) {
    if (const auto it = ids_.find(s); it != ids_.end()) {
        return it->second;
    }
    const auto id = static_cast<Sid>(strings_.size());
    const std::string_view stored = strings_.emplace_back(s);
    ids_.emplace(stored, id);
    return id;
}

std::optional<Sid> StringPool::find(std::string_view s) const {
    if (const auto it = ids_.find(s); it != ids_.end()) {
        return it->second;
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
