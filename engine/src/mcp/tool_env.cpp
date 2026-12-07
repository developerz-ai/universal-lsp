#include "engine/mcp/tool_env.hpp"

#include <algorithm>

namespace ulsp::mcp {

bool SessionState::seen(const std::string& key) {
    const std::scoped_lock lock(mutex_);
    return !sent_.insert(key).second;
}

void SessionState::note_focus(const std::vector<std::string>& items) {
    const std::scoped_lock lock(mutex_);
    for (const auto& item : items) {
        std::erase(focus_, item);
        focus_.push_back(item);
    }
    if (focus_.size() > max_focus) {
        focus_.erase(focus_.begin(),
                     focus_.begin() + static_cast<std::ptrdiff_t>(focus_.size() - max_focus));
    }
}

std::vector<std::string> SessionState::focus() const {
    const std::scoped_lock lock(mutex_);
    return focus_;
}

} // namespace ulsp::mcp
