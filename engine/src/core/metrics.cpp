#include "engine/core/metrics.hpp"

#include "engine/core/error.hpp"

#include <algorithm>
#include <limits>

namespace ulsp::core {

Metrics::Metrics(std::vector<std::string> counter_names)
    : names_(std::move(counter_names)),
      lines_per_stripe_(std::max<std::size_t>(1, (names_.size() + per_line - 1) / per_line)),
      lines_(std::make_unique<Line[]>(stripes * lines_per_stripe_)) {
    if (names_.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw InvariantError("core::Metrics", "more counters than a CounterId can index",
                             "declare fewer counters");
    }
    for (std::size_t i = 0; i < names_.size(); ++i) {
        if (std::find(names_.begin(), names_.begin() + static_cast<std::ptrdiff_t>(i), names_[i]) !=
            names_.begin() + static_cast<std::ptrdiff_t>(i)) {
            throw InvariantError("core::Metrics", "counter '" + names_[i] + "' declared twice",
                                 "give every counter a unique name");
        }
    }
}

CounterId Metrics::counter(std::string_view name) const {
    const auto it = std::ranges::find(names_, name);
    if (it == names_.end()) {
        throw InvariantError("core::Metrics::counter",
                             "counter '" + std::string(name) + "' was never declared",
                             "add it to the name list the Metrics was constructed with");
    }
    return CounterId{static_cast<std::uint32_t>(it - names_.begin())};
}

void Metrics::throw_undeclared(CounterId counter) const {
    throw InvariantError("core::Metrics",
                         "counter id " + std::to_string(counter.value()) + " is not one of the " +
                             std::to_string(names_.size()) + " declared counters",
                         "get ids from Metrics::counter() on the same instance");
}

std::uint64_t Metrics::read(CounterId counter) const {
    std::uint64_t total = 0;
    for (std::size_t stripe = 0; stripe < stripes; ++stripe) {
        total += cell(stripe, counter).load(std::memory_order_relaxed);
    }
    return total;
}

std::vector<std::pair<std::string, std::uint64_t>> Metrics::snapshot() const {
    std::vector<std::pair<std::string, std::uint64_t>> out;
    out.reserve(names_.size());
    for (std::size_t i = 0; i < names_.size(); ++i) {
        out.emplace_back(names_[i], read(CounterId{static_cast<std::uint32_t>(i)}));
    }
    return out;
}

std::size_t Metrics::this_thread_stripe() noexcept {
    static std::atomic<std::size_t> next{0};
    thread_local const std::size_t stripe = next.fetch_add(1, std::memory_order_relaxed) % stripes;
    return stripe;
}

} // namespace ulsp::core
