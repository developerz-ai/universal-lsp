// Handing freed heap back to the kernel. glibc keeps the pages of a large
// transient — a checkpoint's encoded sections, the resolutions decoded while
// the committer restores — and a long-lived process (daemon, MCP) then carries
// its peak as resident memory for life. The owner calls this after such a
// phase; elsewhere (another libc) it is a no-op.
#ifndef ULSP_ENGINE_CORE_HEAP_HPP
#define ULSP_ENGINE_CORE_HEAP_HPP

namespace ulsp::core {

/// Returns free heap pages to the kernel where the allocator supports it.
void release_free_heap() noexcept;

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_HEAP_HPP
