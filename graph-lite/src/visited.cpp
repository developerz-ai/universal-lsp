#include "visited.hpp"

#include <algorithm>
#include <cassert>

namespace graph_lite::internal {
namespace {

// The calling thread's stamp arrays: the idle ones, and how many are lent
// out. Freed when the thread exits.
struct Pool {
    std::vector<std::unique_ptr<Visited::Stamps>> idle;
    size_t lent = 0;
};

Pool& pool() {
    thread_local Pool arrays;
    return arrays;
}

} // namespace

Visited::Visited(uint32_t slots, uint64_t expected) {
    if (small_walk(slots, expected)) {
        size_t size = 16;
        while (size < expected * 2)
            size *= 2;
        table_.assign(size, Entry{kNoIndex, 0});
        return;
    }
    Pool& owner = pool();
    auto& idle = owner.idle;
    // Room for every array this thread owns, so each return is a push_back
    // into reserved capacity and the destructor cannot throw.
    idle.reserve(idle.size() + owner.lent + 1);
    std::unique_ptr<Stamps> stamps;
    if (idle.empty()) {
        stamps = std::make_unique<Stamps>();
    } else {
        stamps = std::move(idle.back());
        idle.pop_back();
    }
    if (stamps->stamps.size() < slots) {
        try {
            stamps->stamps.resize(slots, 0); // 0 is below every live epoch
            stamps->values.resize(slots, 0);
        } catch (...) {
            idle.push_back(std::move(stamps)); // reserved above
            throw;
        }
    }
    if (++stamps->epoch == 0) { // wrapped: old stamps could alias
        std::fill(stamps->stamps.begin(), stamps->stamps.end(), 0);
        stamps->epoch = 1;
    }
    stamped_ = std::move(stamps);
    ++owner.lent;
}

Visited::~Visited() {
    if (!stamped_)
        return;
    Pool& owner = pool();
    owner.idle.push_back(std::move(stamped_)); // capacity reserved at construction
    --owner.lent;
}

bool Visited::insert(uint32_t node, uint32_t value) {
    if (stamped_) {
        if (stamped_->stamps[node] == stamped_->epoch)
            return false;
        stamped_->stamps[node] = stamped_->epoch;
        stamped_->values[node] = value;
        return true;
    }
    if (find(node) != kNoIndex)
        return false;
    if ((used_ + 1) * 2 > table_.size())
        grow();
    const size_t mask = table_.size() - 1;
    size_t at = static_cast<size_t>(mix64(node)) & mask;
    while (table_[at].node != kNoIndex)
        at = (at + 1) & mask;
    table_[at] = Entry{node, value};
    ++used_;
    return true;
}

void Visited::grow() {
    std::vector<Entry> grown(table_.size() * 2, Entry{kNoIndex, 0});
    const size_t mask = grown.size() - 1;
    for (const Entry& e : table_) {
        if (e.node == kNoIndex)
            continue;
        size_t at = static_cast<size_t>(mix64(e.node)) & mask;
        while (grown[at].node != kNoIndex)
            at = (at + 1) & mask;
        grown[at] = e;
    }
    table_.swap(grown);
}

} // namespace graph_lite::internal
