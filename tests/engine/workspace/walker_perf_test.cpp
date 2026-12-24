// Perf smoke (label `integration`): a synthetic tree, walked and hashed warm
// on 4 workers. Slice 08's target is <= 1.5 s for 100k files on 4 cores in a
// release build, so an optimised build walks 100k and REPORTS the time. Under
// Debug and ASan the number means nothing, so they walk 10k — the same 1000
// directories, the same pool — and assert the same correctness in a tenth the
// time. The gated benchmark lives with the other perf budgets (plan 101, slice 23).
#include "../core/temp_dir.hpp"
#include "engine/workspace/file_table.hpp"
#include "engine/workspace/walker.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using namespace ulsp::workspace;

#if defined(NDEBUG) && !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__)
constexpr int files_per_dir = 100; // the measured size: 100k files
#else
constexpr int files_per_dir = 10; // nothing measured: correctness over 10k
#endif
constexpr int top_dirs = 100;
constexpr int sub_dirs = 10;
constexpr std::size_t total = std::size_t{top_dirs} * sub_dirs * files_per_dir;

TEST(EngineWalkerPerf, SyntheticTreeWalksAndHashesEveryFile) {
    const ulsp::test::TempDir dir;
    const std::string body(512, 'x');
    for (int t = 0; t < top_dirs; ++t) {
        for (int s = 0; s < sub_dirs; ++s) {
            const fs::path d = dir.path() / ("t" + std::to_string(t)) / ("s" + std::to_string(s));
            fs::create_directories(d);
            for (int f = 0; f < files_per_dir; ++f) {
                std::ofstream(d / ("f" + std::to_string(f) + ".c")) << body << t << s << f;
            }
        }
    }

    ulsp::core::BackgroundPool pool(4);
    const Config config;
    const TrackedFiles tracked;
    const IgnoreLayer base{nullptr, {}};
    double best_ms = 0;
    for (int round = 0; round < 2; ++round) { // round 0 warms the page and dentry caches
        const auto start = std::chrono::steady_clock::now();
        const WalkResult walked =
            walk(WalkSpec{dir.path(), "", {{"", &base}}, &config, &tracked}, pool);
        std::vector<std::string> paths;
        std::vector<std::uint64_t> sizes;
        paths.reserve(walked.files.size());
        for (const WalkedFile& f : walked.files) {
            paths.push_back(f.path);
            sizes.push_back(f.stat.size);
        }
        const auto reads = read_contents(dir.path(), paths, sizes, pool);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        ASSERT_EQ(walked.files.size(), total);
        ASSERT_EQ(reads.size(), total);
        for (const ContentRead& r : reads) {
            ASSERT_TRUE(r.content.has_value()) << r.problem;
        }
        best_ms = std::chrono::duration<double, std::milli>(elapsed).count();
    }
    std::printf("[ perf ] %zu files walk+hash warm on 4 workers: %.0f ms (target <= 1500 ms "
                "for 100k, release)\n",
                total, best_ms);
    RecordProperty("walk_hash_warm_ms", std::to_string(static_cast<long long>(best_ms)));
}

} // namespace
