#include "engine/core/helpers.hpp"

#include <algorithm>
#include <atomic>
#include <exception>
#include <vector>

namespace ulsp::core {

void Helpers::each(std::size_t n, const std::function<void(std::size_t)>& work) {
    std::atomic<std::size_t> next{0};
    const auto run = [&] {
        try {
            for (auto i = next.fetch_add(1); i < n; i = next.fetch_add(1)) {
                work(i);
            }
        } catch (...) {
            next = n;
            throw;
        }
    };
    std::exception_ptr failed;
    const auto keep = [&](const auto& step) {
        try {
            step();
        } catch (...) {
            failed = failed ? failed : std::current_exception();
        }
    };
    // Whatever goes wrong, who was handed `run` is waited for: it is of this frame.
    std::vector<TaskHandle> others;
    keep([&] {
        const auto wanted = std::min(threads_, n);
        // A smaller one there is has nothing to do: each() waits for all of its work.
        if (wanted > 1 && started() < wanted - 1) {
            pool_.emplace(wanted - 1);
        }
        others.reserve(wanted);
        while (others.size() + 1 < wanted) {
            others.push_back(pool_->submit(0, [&](const std::stop_token&) { run(); }));
        }
    });
    keep(run);
    for (const auto& other : others) {
        keep([&] { other.wait(); });
    }
    if (failed) {
        std::rethrow_exception(failed);
    }
}

} // namespace ulsp::core
