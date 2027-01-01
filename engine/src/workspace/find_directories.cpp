#include "workspace/find_directories.hpp"

#include "engine/core/error.hpp"
#include "engine/workspace/config.hpp"
#include "engine/workspace/git_index.hpp"
#include "engine/workspace/gitignore.hpp"
#include "engine/workspace/worktree.hpp"
#include "workspace/dir_reader.hpp"
#include "workspace/git_rules.hpp"

#include <memory>
#include <optional>
#include <utility>

namespace ulsp::workspace {
namespace {

Config config_of(const std::filesystem::path& root, const std::string& prefix) {
    try {
        return Config::load(root, prefix);
    } catch (const core::Error&) { // the workspace says that it is broken
        return Config(prefix);
    }
}

TrackedFiles tracked_by(const std::optional<GitLayout>& git) {
    try {
        return git ? read_git_index(*git) : TrackedFiles{};
    } catch (const core::Error&) { // names alone decide then, as for the walk
        return {};
    }
}

struct Entered {
    std::string dir; // workspace-relative, trailing '/'
    const IgnoreLayer* above = nullptr;
    bool tracked_only = false; // git ignores it: only what it tracks there
};

} // namespace

std::vector<std::string> find_directories(const std::filesystem::path& root,
                                          const std::function<bool(std::string_view)>& wanted,
                                          const std::function<bool()>& expired) {
    std::vector<std::string> out;
    const auto top = detail::RootHandle::open(root);
    if (!top) {
        return out;
    }
    const auto git = find_git_layout(root);
    const auto prefix = detail::prefix_for(root, git);
    const auto config = config_of(root, prefix);
    const auto tracked = tracked_by(git);
    IgnoreTree tree;
    std::vector<Entered> ahead{
        {"", detail::layers_above(tree, git, GitEnv::from_environment(), prefix)}};
    while (!ahead.empty() && !(expired && expired())) {
        const auto at = std::move(ahead.back());
        ahead.pop_back();
        auto reader = detail::DirReader::open(top.value(), at.dir);
        if (!reader) {
            continue;
        }
        // Everything below such a one is ignored, whatever a `.gitignore` in there says.
        std::optional<std::string> rules = "*";
        if (!at.tracked_only) {
            auto own = reader.value().read_gitignore();
            rules = own ? std::move(own).value() : std::nullopt;
        }
        const auto* layer = at.above;
        if (rules) {
            layer = tree.adopt(std::make_unique<IgnoreLayer>(
                IgnoreLayer{layer, IgnoreRules::parse(*rules, prefix + at.dir)}));
        }
        for (;;) {
            const auto next = reader.value().next();
            if (!next) {
                break;
            }
            const std::optional<detail::DirEntry>& listed = next.value();
            if (!listed) {
                break;
            }
            const auto& entry = *listed;
            if (entry.kind != detail::EntryKind::directory) {
                continue;
            }
            auto path = at.dir + entry.name;
            if (wanted(entry.name)) {
                out.push_back(std::move(path));
                continue;
            }
            const auto verdict = config.verdict(layer, tracked, prefix + path, true);
            if (verdict == Verdict::take || verdict == Verdict::take_tracked) {
                ahead.push_back({path + "/", layer, verdict == Verdict::take_tracked});
            }
        }
    }
    return out;
}

} // namespace ulsp::workspace
