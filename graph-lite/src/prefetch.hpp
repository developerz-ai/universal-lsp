// Cache hints: ask for the line at `at` ahead of the load or store that needs it.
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

// The same for a line about to be written.
inline void prefetch_write(const void* at) noexcept {
#if defined(__GNUC__) || defined(__clang__)
    __builtin_prefetch(at, 1);
#else
    static_cast<void>(at);
#endif
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_PREFETCH_HPP
