// The allocation half of every append in the store. Callers that must keep the
// strong guarantee reserve every vector an operation will touch first, then
// push into reserved capacity, which cannot throw. Growth is geometric (x1.5)
// so an append stays amortized O(1) while the slack it leaves stays within the
// footprint budget; the exact-sized arrays of a base segment never pass
// through here.
#ifndef GRAPH_LITE_GROW_HPP
#define GRAPH_LITE_GROW_HPP

#include <algorithm>
#include <cstddef>

namespace graph_lite::internal {

template <typename Vector>
void reserve_for(Vector& vector, size_t needed) {
    if (needed > vector.capacity())
        vector.reserve(std::max<size_t>({needed, vector.capacity() + vector.capacity() / 2, 8}));
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_GROW_HPP
