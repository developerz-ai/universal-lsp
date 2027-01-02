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

SessionState::Rounds SessionState::rounds_of(core::Hash128 call) const {
    const std::scoped_lock lock(mutex_);
    const auto known = std::ranges::find(rounds_, call, &std::pair<core::Hash128, Rounds>::first);
    return known == rounds_.end() ? Rounds{} : known->second;
}

void SessionState::note_rounds(core::Hash128 call, Rounds rounds) {
    const std::scoped_lock lock(mutex_);
    std::erase_if(rounds_, [&](const auto& each) { return each.first == call; });
    if (rounds_.size() == max_rounds) {
        rounds_.erase(rounds_.begin());
    }
    rounds_.emplace_back(call, std::move(rounds));
}

void SessionState::note_preview(core::Hash128 call, core::Hash128 shown) {
    const std::scoped_lock lock(mutex_);
    const auto known = std::ranges::find(previews_, call, &Shown::call);
    if (known == previews_.end()) {
        previews_.push_back({call, shown});
    } else {
        known->edits = shown;
    }
}

SessionState::Preview SessionState::preview_of(core::Hash128 call, core::Hash128 writes) const {
    const std::scoped_lock lock(mutex_);
    const auto known = std::ranges::find(previews_, call, &Shown::call);
    if (known == previews_.end()) {
        return resumed_ ? Preview::unknown : Preview::none;
    }
    return known->edits == writes ? Preview::same : Preview::other;
}

bool SessionState::is_whole(core::Hash128 edits) const {
    const std::scoped_lock lock(mutex_);
    return whole_.contains(edits);
}

void SessionState::note_whole(core::Hash128 edits) {
    const std::scoped_lock lock(mutex_);
    if (whole_.size() == max_whole) {
        whole_.clear();
    }
    whole_.insert(edits);
}

bool SessionState::tell_first(core::Hash128 call) {
    const std::scoped_lock lock(mutex_);
    return told_.insert(call).second;
}

std::vector<std::string> SessionState::focus() const {
    const std::scoped_lock lock(mutex_);
    return focus_;
}

} // namespace ulsp::mcp
