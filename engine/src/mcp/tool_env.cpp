#include "engine/mcp/tool_env.hpp"

#include <algorithm>

namespace ulsp::mcp {

bool SessionState::sent(const std::string& key) const {
    const std::scoped_lock lock(mutex_);
    return sent_.contains(key);
}

void SessionState::note_sent(const std::vector<render::ShownSource>& sources,
                             std::string_view answer) {
    for (const auto& source : sources) {
        // From the start of a line: "12\tx" is in "112\tx" too.
        if (!source.lines.empty() && answer.find("\n" + source.lines) != std::string_view::npos) {
            const std::scoped_lock lock(mutex_);
            sent_.insert(source.key);
        }
    }
}

void SessionState::note_epoch(const std::filesystem::path& root, std::uint64_t epoch) {
    if (resumed_) {
        const std::scoped_lock lock(mutex_);
        epochs_.emplace(root, epoch);
    }
}

bool SessionState::knows_epoch(const std::filesystem::path& root, std::uint64_t epoch) const {
    const std::scoped_lock lock(mutex_);
    return !resumed_ || epochs_.contains({root, epoch});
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

void SessionState::note_preview(core::Hash128 call, core::Hash128 shown) {
    const std::scoped_lock lock(mutex_);
    std::erase_if(previews_, [&](const auto& each) { return each.first == call; });
    if (previews_.size() == max_previews) {
        previews_.erase(previews_.begin());
    }
    previews_.emplace_back(call, shown);
}

std::optional<core::Hash128> SessionState::take_preview(core::Hash128 call) {
    const std::scoped_lock lock(mutex_);
    const auto found =
        std::ranges::find(previews_, call, &std::pair<core::Hash128, core::Hash128>::first);
    if (found == previews_.end()) {
        return std::nullopt;
    }
    const auto shown = found->second;
    previews_.erase(found);
    return shown;
}

std::vector<std::string> SessionState::focus() const {
    const std::scoped_lock lock(mutex_);
    return focus_;
}

} // namespace ulsp::mcp
