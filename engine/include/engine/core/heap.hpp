// Handing freed heap back to the kernel. The allocator keeps the pages of a
// large transient — a checkpoint's encoded sections, the resolutions decoded
// while the committer restores — and a long-lived process (daemon, MCP) then
// carries its peak as resident memory for life. The owner calls this after
// such a phase. mimalloc (the release `ulsp` binary's allocator) collects the
// calling thread's heap and purges what its arenas hold free; glibc trims; on
// any other allocator it is a no-op.
#ifndef ULSP_ENGINE_CORE_HEAP_HPP
#define ULSP_ENGINE_CORE_HEAP_HPP

namespace ulsp::core {

/// Returns free heap pages to the kernel: `mi_collect(true)` when mimalloc is
/// linked in, `malloc_trim(0)` on glibc.
void release_free_heap() noexcept;

/// Returns what the calling thread's heap holds free to the kernel: mimalloc
/// keeps a thread's freed pages until that thread next allocates, so a worker
/// going idle calls this. `mi_collect(true)` when mimalloc is linked in;
/// nothing on glibc, whose freed chunks go back to shared arenas.
void release_thread_heap() noexcept;

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_HEAP_HPP
