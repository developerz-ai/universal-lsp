// One step of handing list entries to a reader. A reader that returns bool stops
// the list with false; one that returns nothing sees it to the end.
#ifndef GRAPH_LITE_VISIT_HPP
#define GRAPH_LITE_VISIT_HPP

#include <cstdint>
#include <type_traits>

namespace graph_lite::internal {

// False: the reader wants no more.
template <typename Fn>
inline bool visit(Fn& fn, uint32_t neighbor, uint32_t edge) noexcept(noexcept(fn(neighbor, edge))) {
    if constexpr (std::is_same_v<decltype(fn(neighbor, edge)), bool>) {
        return fn(neighbor, edge);
    } else {
        fn(neighbor, edge);
        return true;
    }
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_VISIT_HPP
