// FreshIndex: a batch's fresh id -> its row, for graph_lite_batch_apply
// (batch_apply.cpp).
#ifndef GRAPH_LITE_FRESH_INDEX_HPP
#define GRAPH_LITE_FRESH_INDEX_HPP

#include "graph-lite.h"

#include "u64_map.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace graph_lite::internal {

inline constexpr uint64_t kNone = UINT64_MAX;

// Fresh id -> index into the batch's fresh rows. Batches over a reservation
// add consecutive ids, so while they do, the index is arithmetic; the first
// id out of that run switches to a hash map holding every id so far.
class FreshIndex {
public:
    explicit FreshIndex(size_t expected) : expected_(expected) {}

    [[nodiscard]] uint64_t find(graph_lite_id id) const noexcept {
        if (run_)
            return id - first_ < size_ ? id - first_ : kNone;
        const uint64_t* found = map_.find(id);
        return found ? U64Map::value(found) : kNone;
    }

    // `ids` holds every id added so far; id is the next one, not yet in it.
    void add(graph_lite_id id, const std::vector<graph_lite_id>& ids) {
        if (run_ && (size_ == 0 || id == first_ + size_)) {
            if (size_ == 0)
                first_ = id;
            ++size_;
            return;
        }
        if (run_) {
            map_.reserve(expected_);
            for (size_t k = 0; k < ids.size(); ++k)
                map_.insert_reserved(ids[k], k);
            run_ = false;
        }
        map_.insert_reserved(id, ids.size());
    }

private:
    size_t expected_;
    bool run_ = true;
    graph_lite_id first_ = 0;
    uint64_t size_ = 0;
    U64Map map_;
};

} // namespace graph_lite::internal

#endif // GRAPH_LITE_FRESH_INDEX_HPP
