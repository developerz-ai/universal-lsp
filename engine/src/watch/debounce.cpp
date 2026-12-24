#include "engine/watch/debounce.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::watch {

Debouncer::Debouncer(DebounceConfig config, const core::Clock& clock) : clock_(clock) {
    configure(config);
}

void Debouncer::configure(DebounceConfig config) {
    if (config.quiet.count() <= 0 || config.max_wait < config.quiet) {
        throw core::ConfigError("watch::Debouncer",
                                "quiet=" + std::to_string(config.quiet.count()) +
                                    "ms max_wait=" + std::to_string(config.max_wait.count()) + "ms",
                                "quiet must be positive and max_wait >= quiet "
                                "(docs/engine/config.md [watch])");
    }
    config_ = config;
}

void Debouncer::add(std::string_view path, ChangeKind kind, Priority priority) {
    const auto now = clock_.now();
    if (!first_) {
        first_ = now;
    }
    last_ = now;
    ++raw_;
    if (kind == ChangeKind::subtree) {
        subtrees_.emplace(path);
        return;
    }
    const auto [it, inserted] = paths_.try_emplace(std::string(path), priority);
    if (!inserted && priority == Priority::interactive) {
        it->second = Priority::interactive;
    }
}

std::optional<Debouncer::time_point> Debouncer::due() const {
    if (!first_) {
        return std::nullopt;
    }
    return std::min(last_ + config_.quiet, *first_ + config_.max_wait);
}

std::optional<Batch> Debouncer::take_due() {
    const auto when = due();
    if (!when || clock_.now() < *when) {
        return std::nullopt;
    }
    return flush();
}

std::optional<Batch> Debouncer::flush() {
    if (!first_) {
        return std::nullopt;
    }
    Batch batch;
    batch.raw_events = raw_;
    // Sorted, so an ancestor precedes everything under it.
    for (const std::string& dir : subtrees_) {
        if (batch.subtrees.empty() || !dir.starts_with(batch.subtrees.back())) {
            batch.subtrees.push_back(dir);
        }
    }
    const auto covered = [&](const std::string& path) {
        return std::any_of(batch.subtrees.begin(), batch.subtrees.end(),
                           [&](const std::string& dir) { return path.starts_with(dir); });
    };
    for (const auto& [path, priority] : paths_) {
        if (!covered(path)) {
            (priority == Priority::interactive ? batch.interactive : batch.background)
                .push_back(path);
        }
    }
    paths_.clear();
    subtrees_.clear();
    raw_ = 0;
    first_.reset();
    return batch;
}

} // namespace ulsp::watch
