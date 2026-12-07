// Visited maps for walks: dense node -> u32 value (a queue index, a parent),
// in one of two shapes chosen per walk.
//
//   - Stamped. A u32 stamp array sized to the node slots, owned by the
//     calling thread and reused across walks: a walk takes a fresh epoch, so
//     clearing N entries is one increment, not a memset. Arrays are pooled
//     per thread so nested walks (a bidirectional search holds two) each get
//     their own. Threads never share one: concurrent readers on a snapshot
//     each use their own pool.
//   - Small. Open addressing over (node, value) when the walk is bounded far
//     below the graph — expected reach under N/64 — where even touching a
//     4N-byte array would dominate the walk.
#ifndef GRAPH_LITE_VISITED_HPP
#define GRAPH_LITE_VISITED_HPP

#include "id_rank.hpp" // kNoIndex
#include "u64_map.hpp" // mix64

#include <cstdint>
#include <memory>
#include <vector>

namespace graph_lite::internal {

class Visited {
public:
    // `expected` bounds how many nodes the walk may insert (UINT64_MAX:
    // unknown). Throws on allocation failure.
    Visited(uint32_t slots, uint64_t expected);
    ~Visited();
    Visited(const Visited&) = delete;
    Visited& operator=(const Visited&) = delete;

    [[nodiscard]] bool contains(uint32_t node) const noexcept {
        if (stamped_)
            return stamped_->stamps[node] == stamped_->epoch;
        return find(node) != kNoIndex;
    }

    // The value stored for node, or kNoIndex when absent.
    [[nodiscard]] uint32_t find(uint32_t node) const noexcept {
        if (stamped_)
            return stamped_->stamps[node] == stamped_->epoch ? stamped_->values[node] : kNoIndex;
        if (table_.empty())
            return kNoIndex;
        const size_t mask = table_.size() - 1;
        for (size_t at = static_cast<size_t>(mix64(node)) & mask;; at = (at + 1) & mask) {
            if (table_[at].node == kNoIndex)
                return kNoIndex;
            if (table_[at].node == node)
                return table_[at].value;
        }
    }

    // Adds node -> value; false (and no change) if node is present. May throw
    // in the small shape when the table grows.
    bool insert(uint32_t node, uint32_t value);

    // Set use: adds node with no value, sparing the stamped shape a write to
    // its value array. find() is meaningless for nodes added this way.
    bool insert(uint32_t node) {
        if (stamped_) {
            if (stamped_->stamps[node] == stamped_->epoch)
                return false;
            stamped_->stamps[node] = stamped_->epoch;
            return true;
        }
        return insert(node, 0);
    }

    // Pooled stamp arrays, exposed for tests and accounting.
    struct Stamps {
        std::vector<uint32_t> stamps;
        std::vector<uint32_t> values;
        uint32_t epoch = 0;
    };

private:
    struct Entry {
        uint32_t node;
        uint32_t value;
    };

    void grow();

    std::unique_ptr<Stamps> stamped_; // borrowed from the thread's pool
    std::vector<Entry> table_;
    size_t used_ = 0;
};

// Walks bounded below this reach use the small shape.
[[nodiscard]] inline bool small_walk(uint32_t slots, uint64_t expected) noexcept {
    return expected < slots / 64;
}

} // namespace graph_lite::internal

#endif // GRAPH_LITE_VISITED_HPP
