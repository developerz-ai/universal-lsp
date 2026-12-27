#include "engine/cache/overlay.hpp"

#include "engine/cache/usage.hpp"
#include "engine/cache/workspace_root.hpp"
#include "engine/workspace/worktree.hpp"

#include <algorithm>
#include <string>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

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
    if (!git) {
        return std::nullopt;
    }
    std::error_code ec;
    const fs::path below = fs::weakly_canonical(root, ec).lexically_relative(git->work_root);

    struct Candidate {
        bool same_commit;
        bool main;
        fs::file_time_type written;
        fs::path root;
        fs::path dir;
    };

    std::vector<Candidate> candidates;
    const std::string commit = workspace::head_commit(git->git_dir, git->common_dir);
    for (const workspace::Checkout& other : workspace::other_checkouts(*git)) {
        const fs::path at = (other.root / below).lexically_normal();
        if (!fs::is_directory(at, ec)) {
            continue;
        }
        fs::path dir = cache_dir_for(at, env);
        const auto written = fs::last_write_time(dir / index_file, ec);
        if (!ec) {
            candidates.push_back({!commit.empty() && other.commit == commit, other.main, written,
                                  other.root, std::move(dir)});
        }
    }
    std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) {
        return std::tie(b.same_commit, b.main, b.written, a.root) <
               std::tie(a.same_commit, a.main, a.written, b.root);
    });
    for (Candidate& candidate : candidates) {
        try {
            const CheckpointMeta meta = read_meta(candidate.dir);
            if (meta.complete && (candidate.main || meta.base_dir.empty())) {
                return std::move(candidate.dir);
            }
        } catch (const CacheRejected&) {
            continue; // damaged: its own workspace says so when it opens it
        }
    }
    return std::nullopt;
}

std::optional<fs::path> index_before_update(const fs::path& root, const CacheEnv& env) {
    std::error_code ec;
    const fs::path own = cache_dir_for(root, env);
    if (fs::exists(own / index_file, ec) || no_project_in(root, env)) {
        return std::nullopt;
    }
    const auto here = root_identity(root);
    std::optional<fs::path> last;
    WallTime used;
    for (const fs::path& dir : caches_of_other_versions(own)) {
        const auto usage = read_usage(dir).usage;
        // Of another tree at this path: a clone somebody else had indexed.
        if (usage && here && same_tree(usage->identity, *here) &&
            fs::exists(dir / index_file, ec) && (!last || usage->last_used > used)) {
            last = dir;
            used = usage->last_used;
        }
    }
    return last && !default_base_dir(root, env) ? last : std::nullopt;
}

} // namespace ulsp::cache
