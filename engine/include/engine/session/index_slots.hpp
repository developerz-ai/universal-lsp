// How many workspaces of one process index in bulk at a time. Each workspace has
// a pool the size of the machine and its own half-built graph: ten repositories
// opened together would share the cores ten ways and hold ten peaks at once.
//
// What takes a slot is bulk work only (more pending files than a request
// integrates in one go). Loading, the walk and what a single request needs take
// none, so a workspace answers however many others are indexing.
//
// Two ways in. A request that waits for the whole index `take`s: first come,
// first served, before any background work. The background `try_take`s between
// requests and keeps its slot from chunk to chunk until it is done or a request
// is `wanted`ing one. A request waits on its client's thread, never on the host's,
// holds no slot while it does, and stops waiting with its client.
//
// With one slot it is whose turn it is: to write files (WorkspaceHost::writers).
#ifndef ULSP_ENGINE_SESSION_INDEX_SLOTS_HPP
#define ULSP_ENGINE_SESSION_INDEX_SLOTS_HPP

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <set>
#include <stop_token>
#include <utility>

namespace ulsp::session {

class IndexSlots {
public:
    static constexpr std::size_t default_count = 2;

    /// Throws ConfigError for 0: nothing would ever be indexed.
    explicit IndexSlots(std::size_t count = default_count);
    ~IndexSlots() = default;
    IndexSlots(const IndexSlots&) = delete;
    IndexSlots& operator=(const IndexSlots&) = delete;
    IndexSlots(IndexSlots&&) = delete;
    IndexSlots& operator=(IndexSlots&&) = delete;

    /// One slot, given back on destruction. Must not outlive its IndexSlots.
    class Slot {
    public:
        explicit Slot(IndexSlots& from) noexcept : from_(&from) {}

        ~Slot() {
            if (from_ != nullptr) {
                from_->give_back();
            }
        }

        Slot(Slot&& other) noexcept : from_(std::exchange(other.from_, nullptr)) {}

        Slot& operator=(Slot&& other) noexcept {
            Slot(std::move(other)).swap(*this);
            return *this;
        }

        Slot(const Slot&) = delete;
        Slot& operator=(const Slot&) = delete;

    private:
        void swap(Slot& other) noexcept { std::swap(from_, other.from_); }

        IndexSlots* from_;
    };

    /// Waits for a slot on a request's behalf; none when `until` passes first.
    /// Throws Cancelled when `stop` fires.
    std::optional<Slot> take(const std::stop_token& stop,
                             std::chrono::steady_clock::time_point until);

    /// A slot for background work, if one is free and no request waits for it.
    std::optional<Slot> try_take();

    /// Requests waiting in `take`.
    std::size_t waiting() const;

    /// One waits: background work gives its slot back at its next chunk.
    bool wanted() const { return waiting() != 0; }

private:
    void give_back() noexcept;

    mutable std::mutex mutex_;
    std::condition_variable_any freed_;
    std::size_t free_;
    std::uint64_t next_ticket_ = 0;
    std::set<std::uint64_t> waiting_; // the oldest ticket is served first
};

} // namespace ulsp::session

#endif // ULSP_ENGINE_SESSION_INDEX_SLOTS_HPP
