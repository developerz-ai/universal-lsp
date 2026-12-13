// A read hint: ask for the cache line at `at` ahead of the load that needs it.
// Never required for correctness, and nothing at all where the compiler has no
// spelling for it.
#ifndef GRAPH_LITE_PREFETCH_HPP
#define GRAPH_LITE_PREFETCH_HPP

namespace graph_lite::internal {

inline void prefetch(const void* at) noexcept {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(at);
#else
    static_cast<void>(at);
#endif
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_PREFETCH_HPP
