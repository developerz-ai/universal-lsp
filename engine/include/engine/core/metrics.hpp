// Counters for `status` and observability (spec §13). Increments are
// lock-free and uncontended: each thread writes its own cache-line-aligned
// stripe; a read merges the stripes. Reads are for humans and agents asking
// "what is the daemon doing", so they may be a few increments behind.
#ifndef ULSP_ENGINE_CORE_METRICS_HPP
#define ULSP_ENGINE_CORE_METRICS_HPP

#include "engine/core/strong_id.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ulsp::core {

using CounterId = StrongId<struct CounterIdTag, std::uint32_t>;

class Metrics {
public:
    /// Stripes, not threads: two threads may share a stripe, which costs only
    /// contention, never a lost count.
    static constexpr std::size_t stripes = 64;

    /// The counter set is fixed at construction; a duplicate name is an `InvariantError`.
    explicit Metrics(std::vector<std::string> counter_names);

    /// Throws `InvariantError` for a name that was never declared.
    CounterId counter(std::string_view name) const;

    /// An id this instance never handed out is an `InvariantError`, as for `read`.
    void add(CounterId counter, std::uint64_t amount = 1) {
        cell(this_thread_stripe(), counter).fetch_add(amount, std::memory_order_relaxed);
    }

    /// Sum over every stripe.
    std::uint64_t read(CounterId counter) const;

    /// Every counter, by name, in declaration order.
    std::vector<std::pair<std::string, std::uint64_t>> snapshot() const;

private:
    static std::size_t this_thread_stripe() noexcept;
    [[noreturn]] void throw_undeclared(CounterId counter) const;

    static constexpr std::size_t per_line = 8;

    /// One cache line of counters; a stripe is whole lines, so two stripes
    /// never share a line (no false sharing between threads).
    struct alignas(64) Line {
        std::array<std::atomic<std::uint64_t>, per_line> cells{};
    };

    /// The one indexing seam: an undeclared id would land in another stripe's
    /// line, or past the allocation on the last stripe.
    std::atomic<std::uint64_t>& cell(std::size_t stripe, CounterId counter) const {
        const std::size_t index = counter.value();
        if (index >= names_.size()) {
            throw_undeclared(counter);
        }
        return lines_[(stripe * lines_per_stripe_) + (index / per_line)].cells[index % per_line];
    }

    std::vector<std::string> names_;
    std::size_t lines_per_stripe_;
    std::unique_ptr<Line[]> lines_;
};

} // namespace ulsp::core

#endif // ULSP_ENGINE_CORE_METRICS_HPP
