// Interactive latency under background indexing (spec §6.4, plan 101 slice
// 15): while this repository is indexed from scratch on every core, hover on
// an open document stays within its budget — the interactive pool answers
// from the open buffer and published snapshots, never waiting on the index.
//
// Wall-clock timing is measured here, not slept on. The budget is the
// spec's 30 ms p99 in optimised builds; debug and sanitizer builds run the
// same scenario against a scaled budget (their timing says little). That
// nothing interactive waits on the indexer is proved without a clock, by
// holding every index worker: lsp_starvation_test.cpp.
#include "lsp_fixture.hpp"

#include <algorithm>
#include <iostream>

namespace ulsp::test {
namespace {

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
constexpr bool sanitized = true;
#elif defined(__has_feature)
constexpr bool sanitized = __has_feature(address_sanitizer) || __has_feature(thread_sanitizer);
#else
constexpr bool sanitized = false;
#endif

// 30 ms is the spec's p99 (spec 6.4), held by the plain build. A sanitized build only proves
// the interactive pool is not starved: a starved hover waits seconds behind the background
// index, while a sanitized one on a box busy outside ctest measured p99 331 ms (issue #397).
#if defined(NDEBUG)
constexpr double budget_scale = sanitized ? 30.0 : 1.0;
#else
constexpr double budget_scale = sanitized ? 30.0 : 3.0;
#endif

constexpr double p99_budget_ms = 30.0 * budget_scale;

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
static_assert(p99_budget_ms == 900.0);
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
static_assert(p99_budget_ms == 900.0);
#elif defined(NDEBUG)
static_assert(p99_budget_ms == 30.0);
#else
static_assert(p99_budget_ms == 90.0);
#endif
#elif defined(NDEBUG)
static_assert(p99_budget_ms == 30.0);
#else
static_assert(p99_budget_ms == 90.0);
#endif

class LspLatency : public LspFixture {};

TEST_F(LspLatency, HoverP99WhileTheRepositoryIndexes) {
    index_threads_ = 0; // every core indexes
    const fs::path root = fs::canonical(ULSP_REPO_ROOT);
    start(R"(["utf-16"])", {lsp::path_to_uri(root)});

    const fs::path file = root / "engine/src/lsp/server.cpp";
    const std::string text = slurp(file);
    const std::string doc = lsp::path_to_uri(file);
    open(doc, text, "cpp");
    // Hover the first call of build_capabilities: a definition in this file.
    const std::size_t at_byte = text.find("build_capabilities(out");
    ASSERT_NE(at_byte, std::string::npos);
    const auto line = static_cast<std::uint32_t>(
        std::count(text.begin(), text.begin() + static_cast<std::ptrdiff_t>(at_byte), '\n'));
    const auto column = static_cast<std::uint32_t>(at_byte - (text.rfind('\n', at_byte) + 1) + 3);

    const auto state = [&] {
        return std::string(request("ulsp/status", "{}")
                               .result()
                               .require("folders")
                               .elements()
                               .at(0)
                               .require("state")
                               .as_string());
    };
    const bool indexing_before = state() == "loading";

    constexpr int samples = 300;
    std::vector<double> ms;
    ms.reserve(samples);
    for (int i = 0; i < samples; ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        const Reply r = request("textDocument/hover", at(doc, line, column));
        const auto t1 = std::chrono::steady_clock::now();
        ASSERT_EQ(r.error(), 0) << r.message();
        ASSERT_FALSE(r.result().is_null()) << "hover found nothing at " << line << ":" << column;
        ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
    }
    const bool indexing_after = state() == "loading";
    std::sort(ms.begin(), ms.end());
    const double p50 = ms[samples / 2];
    const double p99 = ms[(samples * 99) / 100 - 1];
    std::cout << "hover latency over " << samples << " requests: p50 " << p50 << " ms, p99 " << p99
              << " ms, max " << ms.back()
              << " ms; background index running before: " << (indexing_before ? "yes" : "no")
              << ", after: " << (indexing_after ? "yes" : "no") << " (budget p99 " << p99_budget_ms
              << " ms)\n";
    RecordProperty("hover_p50_ms", std::to_string(p50));
    RecordProperty("hover_p99_ms", std::to_string(p99));
    EXPECT_TRUE(indexing_before) << "the index finished before the first hover: nothing measured";
    EXPECT_LE(p99, p99_budget_ms);
}

} // namespace
} // namespace ulsp::test
