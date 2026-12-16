#include "engine/cache/overlay.hpp"

#include "engine/workspace/worktree.hpp"

#include <system_error>
#include <utility>

namespace ulsp::cache {

namespace fs = std::filesystem;

OverlayBase::OverlayBase(fs::path dir, std::unique_ptr<OverlayBase> below)
    : dir_(std::move(dir)), below_(std::move(below)) {}

std::unique_ptr<OverlayBase>
OverlayBase::open(const fs::path& dir, const std::shared_ptr<indexer::DecodeHealth>& health) {
    return open_at(dir, 0, health);
}

std::unique_ptr<OverlayBase>
OverlayBase::open_at(const fs::path& dir, int depth,
                     const std::shared_ptr<indexer::DecodeHealth>& health) {
    if (depth >= max_depth) {
        throw CacheRejected("cache::OverlayBase::open", "base chain deeper than " +
                                                            std::to_string(max_depth) + " at '" +
                                                            dir.string() + "' (a cycle?)");
    }
    const CheckpointMeta meta = read_meta(dir);
    std::unique_ptr<OverlayBase> below;
    if (!meta.base_dir.empty()) {
        below = open_at(meta.base_dir, depth + 1, health);
    }
    auto base = std::unique_ptr<OverlayBase>(new OverlayBase(dir, std::move(below)));
    base->checkpoint_ = load_checkpoint(
        dir, base->below_ ? base->below_->lookup() : indexer::FactsLookup{}, health);
    if (!base->checkpoint_.missing_facts.empty()) {
        throw CacheRejected("cache::OverlayBase::open",
                            "'" + dir.string() + "' misses facts for " +
                                std::to_string(base->checkpoint_.missing_facts.size()) +
                                " files its own base no longer holds");
    }
    return base;
}

std::shared_ptr<const indexer::Extracted>
OverlayBase::find(const analysis::extract::FactsKey& key) const {
    if (const auto it = checkpoint_.extracted.find(key); it != checkpoint_.extracted.end()) {
        return it->second;
    }
    return below_ ? below_->find(key) : nullptr;
}

indexer::FactsLookup OverlayBase::lookup() const {
    return [this](const analysis::extract::FactsKey& key) { return find(key); };
}

std::optional<fs::path> default_base_dir(const fs::path& root, const CacheEnv& env) {
    const auto git = workspace::find_git_layout(root);
    if (!git || !git->base_checkout) {
        return std::nullopt;
    }
    std::error_code ec;
    if (!fs::is_directory(*git->base_checkout, ec)) {
        return std::nullopt;
    }
    fs::path dir = cache_dir_for(*git->base_checkout, env);
    if (!fs::exists(dir / index_file, ec)) {
        return std::nullopt;
    }
    return dir;
}

} // namespace ulsp::cache
