// Per-job scratch memory. A job (parse a file, answer a request) allocates its
// temporaries from the thread's `JobArena` through `std::pmr`; the `ArenaScope`
// that brackets the job releases all of it at once. Hot-path rationale: a parse
// allocates thousands of short-lived nodes, and one bump pointer beats the
// general allocator for each of them (spec, Performance).
//
// The first 1 MiB block is reused across jobs, so a view that outlives its job
// would silently read the next job's data. Under ASan the block is poisoned on
// release: such a view faults at the read instead of returning a wrong answer —
// but only while it stays poisoned. The next scope on the thread unpoisons the
// block, and a stale read after that returns the new job's bytes undetected.
#ifndef ULSP_ENGINE_CORE_ARENA_HPP
#define ULSP_ENGINE_CORE_ARENA_HPP

#include <cstddef>
#include <memory>
#include <memory_resource>

#if defined(__SANITIZE_ADDRESS__)
#define ULSP_CORE_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define ULSP_CORE_ASAN 1
#endif
#endif

namespace ulsp::core {

class JobArena {
public:
    static constexpr std::size_t block_size = std::size_t{1} << 20;

#if defined(ULSP_CORE_ASAN)
    static constexpr bool poisons_on_release = true;
#else
    static constexpr bool poisons_on_release = false;
#endif

    JobArena();
    ~JobArena();
    JobArena(const JobArena&) = delete;
    JobArena& operator=(const JobArena&) = delete;
    JobArena(JobArena&&) = delete;
    JobArena& operator=(JobArena&&) = delete;

    /// The calling thread's arena, created on first use and freed at thread exit.
    static JobArena& for_this_thread();

private:
    friend class ArenaScope;

    void open();
    void release() noexcept;

    std::unique_ptr<std::byte[]> block_;
    std::pmr::monotonic_buffer_resource resource_;
    bool in_scope_ = false;
};

/// RAII bracket for one job. Everything allocated from `resource()` is freed
/// when the scope ends; scopes do not nest (a nested job would free its
/// parent's memory) — opening a second one throws `InvariantError`.
class ArenaScope {
public:
    explicit ArenaScope(JobArena& arena = JobArena::for_this_thread());
    ~ArenaScope();
    ArenaScope(const ArenaScope&) = delete;
    ArenaScope& operator=(const ArenaScope&) = delete;
    ArenaScope(ArenaScope&&) = delete;
    ArenaScope& operator=(ArenaScope&&) = delete;

    std::pmr::memory_resource* resource() const noexcept { return &arena_.resource_; }

private:
    JobArena& arena_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_ARENA_HPP
