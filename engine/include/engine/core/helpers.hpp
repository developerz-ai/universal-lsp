// Threads that share one question's work with the thread that has to answer it: a list of things
// that have nothing to do with each other, as the files a scan reads for a name. They are a
// BackgroundPool of the question's own, made for the first list that has something for them, no
// larger than that has work for, and joined with the answer. A pool of the workspace would not do:
// a workspace may be unloaded while a request still answers from its snapshot.
#ifndef ULSP_ENGINE_CORE_HELPERS_HPP
#define ULSP_ENGINE_CORE_HELPERS_HPP

#include "engine/core/thread_pool.hpp"

#include <cstddef>
#include <functional>
#include <optional>

namespace ulsp::core {

class Helpers {
public:
    /// At most `threads` work at once, the caller's own among them; 0 and 1: that one alone.
    explicit Helpers(std::size_t threads) : threads_(threads == 0 ? 1 : threads) {}

    std::size_t threads() const noexcept { return threads_; }

    /// How many threads beside the caller's a list can have now: as many as the longest so far had
    /// work for. Each is started and joined for this question alone.
    std::size_t started() const noexcept { return pool_ ? pool_->size() : 0; }

    /// Runs `work(i)` for each i below `n`, each once and in no order. None of it runs any more
    /// when this returns, or throws what one of them threw first: the rest is not begun then.
    void each(std::size_t n, const std::function<void(std::size_t)>& work);

private:
    std::size_t threads_;
    std::optional<BackgroundPool> pool_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_HELPERS_HPP
