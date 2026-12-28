// The part of WorkspaceHost that keeps its cache directory: the lock of the one process
// that writes there (ADR 0015), and the last checkpoint of an index that closes.
#include "engine/cache/location.hpp"
#include "engine/core/error.hpp"
#include "engine/index/workspace_index.hpp"
#include "engine/session/cache_writer.hpp"
#include "engine/session/workspace_host.hpp"
#include "session/host_impl.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

namespace ulsp::session {

namespace fs = std::filesystem;

/// `rm -rf ~/.cache` while this process runs: the lock it holds is of a file nobody finds any
/// more, and the next ulsp would find no index and be told that this one is building it. The
/// deletion may still be under way: then whatever it takes of the new one is missed here again.
void WorkspaceHost::keep_cache() {
    auto& lock = *loaded_->lock;
    auto& index = *loaded_->index;
    std::error_code ec;
    const bool there = lock.held() ? !lock.lost() && !index.checkpoint_lost()
                                   : fs::exists(cache_dir_, ec) || static_cast<bool>(ec);
    if (there) {
        return;
    }
    try {
        cache::ensure_private_dir(cache_dir_);
        lock.try_acquire();
    } catch (const core::Error& e) {
        if (!std::exchange(loaded_->cache_refused, true)) {
            log(core::LogLevel::warn,
                std::string("the cache was deleted under this process, and cannot be written anew, "
                            "not yet: ") +
                    e.what());
        }
        return; // again at the next tick
    }
    loaded_->cache_refused = false;
    loaded_->save_problem.clear();
    background_failed_ = false; // the index has to be saved, whatever it gave up on
    if (lock.held()) {
        log(core::LogLevel::warn, "the cache was deleted under this process: writing it anew to '" +
                                      cache_dir_.string() + "'");
        index.start_writing();
    } else {
        // Another one was there first. This index is as good as its own, and it writes no more.
        index.stop_writing();
    }
    publish_status();
}

void WorkspaceHost::tend_cache() {
    try {
        if (loaded_->index->tend_checkpoint()) {
            loaded_->save_problem.clear();
            publish_status();
        }
    } catch (const std::exception& e) {
        if (std::exchange(loaded_->save_problem, e.what()) != e.what()) { // once, not at every try
            log(core::LogLevel::error, std::string("the index is not saved: ") + e.what());
        }
        publish_status(e.what());
    }
}

void WorkspaceHost::close_index() {
    if (!loaded_->index) {
        return;
    }
    auto& index = *loaded_->index;
    try {
        index.checkpoint();
    } catch (const std::exception& e) {
        log(core::LogLevel::error, std::string("checkpoint failed: ") + e.what());
    }
    // Sessions hold this epoch. What the cache did not get is lost with the
    // index: the next one may not give the same number to another state.
    min_epoch_ = index.epoch() + (index.dirty() ? 1 : 0);
    loaded_->index.reset();
    loaded_->returned.reset();
}

} // namespace ulsp::session
