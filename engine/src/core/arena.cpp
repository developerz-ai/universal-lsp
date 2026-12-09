#include "engine/core/arena.hpp"

#include "engine/core/error.hpp"

#if defined(ULSP_CORE_ASAN)
#include <sanitizer/asan_interface.h>
#endif

namespace ulsp::core {
namespace {

void poison([[maybe_unused]] std::byte* block, [[maybe_unused]] std::size_t size) noexcept {
#if defined(ULSP_CORE_ASAN)
    ASAN_POISON_MEMORY_REGION(block, size);
#endif
}

void unpoison([[maybe_unused]] std::byte* block, [[maybe_unused]] std::size_t size) noexcept {
#if defined(ULSP_CORE_ASAN)
    ASAN_UNPOISON_MEMORY_REGION(block, size);
#endif
}

} // namespace

JobArena::JobArena()
    : block_(std::make_unique_for_overwrite<std::byte[]>(block_size)),
      resource_(block_.get(), block_size, std::pmr::new_delete_resource()) {
    poison(block_.get(), block_size);
}

JobArena::~JobArena() {
    unpoison(block_.get(), block_size);
}

JobArena& JobArena::for_this_thread() {
    thread_local JobArena arena;
    return arena;
}

void JobArena::open() {
    if (in_scope_) {
        throw InvariantError("core::ArenaScope", "an ArenaScope is already open on this arena",
                             "one scope per job: close the outer job's scope first, or give the "
                             "inner work its own JobArena");
    }
    in_scope_ = true;
    unpoison(block_.get(), block_size);
}

void JobArena::release() noexcept {
    // Reconstruct from the original slab. Some standard libraries leave
    // the initial position advanced when release() has no overflow blocks.
    std::destroy_at(&resource_);
    std::construct_at(&resource_, block_.get(), block_size, std::pmr::new_delete_resource());
    poison(block_.get(), block_size);
    in_scope_ = false;
}

ArenaScope::ArenaScope(JobArena& arena) : arena_(arena) {
    arena_.open();
}

ArenaScope::~ArenaScope() {
    arena_.release();
}

} // namespace ulsp::core
