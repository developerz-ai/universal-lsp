// The micro kernels are only a gate if they are deterministic: the same code
// must compute the same answer with the same allocations on every run. A
// kernel that hashes pointers, reads the clock or races threads would make
// scripts/perf/micro.ts flap — this is where that shows first.
#include "counted_alloc.hpp"
#include "engine/core/error.hpp"
#include "micro_kernels.hpp"

#include <gtest/gtest.h>

#include <set>
#include <string>

namespace {

using namespace ulsp;

struct Outcome {
    std::uint64_t checksum = 0;
    perf::Allocations allocations;
};

Outcome run_once(const perf::KernelSpec& spec) {
    // A tenth of the gate's input: determinism does not depend on size, and
    // a debug build runs every kernel twice within the per-test budget.
    constexpr std::uint32_t divisor = 10;
    const auto kernel = spec.prepare(divisor);
    Outcome r;
    r.allocations = perf::count_allocations([&] { r.checksum = kernel->run(); });
    return r;
}

TEST(EngineMicroKernels, EveryKernelIsDeterministicInItsAnswerAndItsAllocations) {
    ASSERT_FALSE(perf::kernels().empty());
    for (const auto& spec : perf::kernels()) {
        SCOPED_TRACE(std::string(spec.name));
        const Outcome first = run_once(spec);
        const Outcome second = run_once(spec);
        EXPECT_NE(first.checksum, 0U) << "a zero checksum is a kernel that computed nothing";
        EXPECT_EQ(first.checksum, second.checksum);
        EXPECT_EQ(first.allocations, second.allocations);
    }
}

TEST(EngineMicroKernels, NamesAreUniqueAndAnUnknownOneIsAConfigErrorListingThem) {
    std::set<std::string_view> names;
    for (const auto& spec : perf::kernels()) {
        EXPECT_TRUE(names.insert(spec.name).second) << spec.name;
        EXPECT_EQ(&perf::kernel(spec.name), &spec);
    }
    try {
        (void)perf::kernel("nope");
        FAIL() << "expected a ConfigError";
    } catch (const core::ConfigError& e) {
        EXPECT_NE(std::string(e.what()).find("search_query"), std::string::npos) << e.what();
    }
}

} // namespace
