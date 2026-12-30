// Which seeds a random run takes (random_saves_test.cpp). The suite has a few of each project: what
// a hundred runs find once is met by thousands, before a release and not at each save.
//
// ULSP_RANDOM_SAVES=deep: every run takes its share of the wide ranges as well, and prints how many
// that are: scripts/random-saves.ts counts them, for the tests are the same ones, and whoever lists
// or selects them needs to know nothing of it.
// ULSP_RANDOM_SAVES=1149,357: these and no other, as a deep run named them. Every test that is
// selected runs them, so select one of the project: `.../shared_packages_seed1_extracted`.
#ifndef ULSP_TESTS_ANALYSIS_RANDOM_SEEDS_HPP
#define ULSP_TESTS_ANALYSIS_RANDOM_SEEDS_HPP

#include <gtest/gtest.h>

#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <system_error>
#include <vector>

namespace ulsp::analysis::test {

/// A run of a project beside others: the `number`th of `all`, from 0. None of them once `number` is
/// past those.
struct Share {
    std::uint32_t number = 0;
    std::uint32_t all = 1;
};

/// The seeds of one run, whose `own` they are where nothing else is asked for. `wide`: how many
/// there are from 101 on and from 1001 on, for all the runs of the project together.
inline std::vector<std::uint32_t> seeds_of_run(std::vector<std::uint32_t> own, Share share,
                                               std::uint32_t wide) {
    const char* set = std::getenv("ULSP_RANDOM_SAVES"); // NOLINT(concurrency-mt-unsafe)
    if (set == nullptr) {
        return own;
    }
    const std::string_view asked(set);
    if (asked == "deep") {
        std::size_t wider = 0;
        for (auto nth = share.number; share.number < share.all && nth < wide; nth += share.all) {
            own.push_back(101U + nth);
            own.push_back(1001U + nth);
            wider += 2;
        }
        std::printf("[ SEEDS    ] %zu more\n", wider);
        return own;
    }
    std::vector<std::uint32_t> only;
    const char* const end = asked.data() + asked.size();
    for (const char* at = asked.data();; ++at) {
        std::uint32_t seed = 0;
        const auto [next, error] = std::from_chars(at, end, seed);
        if (error != std::errc{} || (next != end && *next != ',')) {
            ADD_FAILURE() << "ULSP_RANDOM_SAVES is '" << asked
                          << "': say 'deep', or the seeds to run, '1149,357'";
            return {};
        }
        only.push_back(seed);
        if (next == end) {
            return only;
        }
        at = next;
    }
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_RANDOM_SEEDS_HPP
