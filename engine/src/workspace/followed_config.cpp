#include "engine/workspace/followed_config.hpp"

#include "engine/core/error.hpp"

#include <utility>

namespace ulsp::workspace {

FollowedConfig::FollowedConfig(std::filesystem::path root, std::string root_prefix)
    : root_(std::move(root)), root_prefix_(std::move(root_prefix)), text_(ConfigText::read(root_)),
      config_(std::make_shared<const Config>(Config::of(text_, root_, root_prefix_))) {}

std::shared_ptr<const Config> FollowedConfig::current() {
    const std::scoped_lock lock(mutex_);
    try {
        ConfigText now = ConfigText::read(root_);
        if (now != text_) {
            config_ = std::make_shared<const Config>(Config::of(now, root_, root_prefix_));
            text_ = std::move(now);
        }
        refusal_.reset();
    } catch (const core::Error& e) {
        refusal_ = {"the settings on disk are not applied, those from before them are: " +
                        e.problem(),
                    e.fix()};
    }
    return config_;
}

std::optional<FollowedConfig::Refusal> FollowedConfig::refusal() const {
    const std::scoped_lock lock(mutex_);
    return refusal_;
}

} // namespace ulsp::workspace
