// The part of WorkspaceHost that gives memory back while it stays loaded: the heaps of its
// pools' threads, and those threads.
#include "engine/core/heap.hpp"
#include "engine/session/workspace_host.hpp"
#include "session/host_impl.hpp"

#include <cstdint>

namespace ulsp::session {
namespace {

/// Files replaced before the pools' threads are woken to give their heaps back: a
/// millisecond of work for each, against the parse of as many files. What sleeping threads
/// hold for nobody is then at most what so many files take.
constexpr std::uint64_t return_memory_after = 64;

} // namespace

void WorkspaceHost::rest_pools() {
    if (!loaded_) {
        return;
    }
    const bool ended = loaded_->pool->rest();
    if (loaded_->bulk_pool->rest() || ended) {
        core::release_thread_heap();
    }
}

void WorkspaceHost::return_memory() {
    const std::uint64_t replaced = loaded_->index->replaced();
    if (const auto& last = loaded_->returned; last && replaced - *last < return_memory_after) {
        return;
    }
    loaded_->returned = replaced;
    loaded_->pool->release_free_heaps();
    loaded_->bulk_pool->release_free_heaps();
    core::release_thread_heap();
}

} // namespace ulsp::session
