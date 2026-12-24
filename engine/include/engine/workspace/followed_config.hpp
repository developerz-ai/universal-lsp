// The configuration of a workspace that stays open. `ulsp.toml` is edited under a running
// daemon, by an agent that says nothing of it, so whoever holds settings asks here again
// before it relies on them.
//
// The bytes are compared, not a stat: they are three small files, read when a batch of
// changes or a request comes, and a rewrite of the same size within one timestamp tick
// would look like none.
#ifndef ULSP_ENGINE_WORKSPACE_FOLLOWED_CONFIG_HPP
#define ULSP_ENGINE_WORKSPACE_FOLLOWED_CONFIG_HPP

#include "engine/workspace/config.hpp"

#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace ulsp::workspace {

class FollowedConfig {
public:
    /// Why the files on disk are not what holds.
    struct Refusal {
        std::string problem;
        std::string fix;
    };

    /// Throws what Config::load throws: a workspace does not open on a broken file.
    FollowedConfig(std::filesystem::path root, std::string root_prefix);

    /// What holds now: another pointer once the files say something else. Files that are
    /// broken, or cannot be read, change nothing: a typo made while the workspace is open
    /// must not take its index away. `refusal` tells until they are mended. Thread-safe.
    std::shared_ptr<const Config> current();

    /// Of the last `current`. Thread-safe.
    std::optional<Refusal> refusal() const;

private:
    const std::filesystem::path root_;
    const std::string root_prefix_;
    mutable std::mutex mutex_;
    ConfigText text_; // what `config_` was made of
    std::shared_ptr<const Config> config_;
    std::optional<Refusal> refusal_;
};

} // namespace ulsp::workspace

#endif // ULSP_ENGINE_WORKSPACE_FOLLOWED_CONFIG_HPP
