#include "mcp/tools/impact_tests.hpp"

#include "engine/core/count.hpp"
#include "engine/index/affected.hpp"
#include "engine/render/affected.hpp"
#include "engine/workspace/config.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/unreadable.hpp"

#include <atomic>

namespace ulsp::mcp {

TestsToRun tests_to_run(const ToolEnv& env, std::span<const std::uint32_t> seeds,
                        const indexer::DiffSeeds& changes, const std::vector<std::string>& unknown,
                        const std::string& told, std::size_t offset, std::size_t limit) {
    const auto& snap = *env.snap;
    TestsToRun out;
    indexer::AffectedAsk ask;
    ask.unknown = !unknown.empty() || !changes.cut.empty();
    ask.gone = changes.gone;
    ask.changed_unindexed = unknown;
    ask.outside = indexer::outside_tests(snap, workspace::Config::load(env.root, ""));
    ask.threads = env.threads_to_use();
    ask.stop = env.deadline.stop();
    std::atomic<bool> cut{changes.gone.cut}; // it was told to stop, not that it ended late
    ask.expired = [&] {
        const bool over = env.deadline.passed();
        if (over) {
            cut = true;
        }
        return over;
    };
    const auto tests = indexer::affected_tests(snap, seeds, env.root, ask);
    const auto total = std::to_string(tests.files.size());

    out.cut = cut;
    render::Frame& f = out.frame;
    const auto& unreadable = snap.status().unreadable;
    if (out.cut || !changes.cut.empty() || !tests.too_large.empty() || !tests.over_limit.empty() ||
        unreadable != nullptr) {
        f.status = "partial";
    }
    if (out.cut) { // time does not bring back what the diff lacks, or the index
        f.retry_after_s = 1;
    }
    f.summary = (tests.all ? "every test file (" + total + ")"
                           : core::counted(tests.files.size(), "test file")) +
                " to run, " + std::to_string(tests.sure.size()) +
                " of them tied to the change by proven edges";
    if (tests.all) {
        f.summary += ": " + render::why_every_test(snap, unknown, changes, tests.doubts,
                                                   ask.outside.has_value());
    } else if (const auto most = render::most_tests(tests); !most.empty()) {
        f.summary += "; " + most;
    }
    if (!tests.too_large.empty()) {
        f.summary += "; " + core::counted(tests.too_large.size(), "file") +
                     " over the size limit may have, or lead to, more";
    }
    if (!tests.over_limit.empty()) {
        f.summary += "; incomplete test coverage: " + std::to_string(tests.over_limit.size()) +
                     " candidates over the 4 MiB index limit";
    }
    if (unreadable != nullptr) {
        f.summary += "; " + core::counted(unreadable->size(), "path") +
                     " cannot be read: a test in there is not listed";
    }
    f.body = told + "tests (" + total + "; the first " + std::to_string(tests.sure.size()) +
             " are proven, the nearest first):\n";
    const auto count = tests.files.size() + tests.over_limit.size();
    auto page = detail::page(count, offset, limit);
    for (std::size_t i = page.begin; i < page.end; ++i) {
        const std::string line =
            i < tests.files.size()
                ? "- " + tests.files[i] + "\n"
                : "not fully searched: " + tests.over_limit[i - tests.files.size()] +
                      " (over 4 MiB)\n";
        if (!page.takes(i, f, line)) {
            break;
        }
        f.body += line;
    }
    if (page.next_cursor) {
        f.body += "- ... " + std::to_string(count - page.end) +
                  (out.cut ? " more (the deadline cut the search: ask again, without a cursor)\n"
                           : " more (the same call with cursor " +
                                 render::quote(*page.next_cursor) + ")\n");
        if (!out.cut) {
            out.next_cursor = std::move(page.next_cursor);
        }
    }
    if (const auto large = render::too_large(tests); !large.empty()) {
        const std::string line = "not listed: " + large + "\n";
        f.body += detail::fits(f, line) ? line : "";
    }
    if (unreadable != nullptr) {
        const auto lines = detail::path_lines(*unreadable, "cannot be read, and may hold a test");
        f.body += detail::fits(f, lines) ? lines : "";
    }
    for (const auto& path : tests.unlisted) {
        const std::string line = "not listed, for no test runner is given it: " + path + "\n";
        if (!detail::fits(f, line)) {
            break;
        }
        f.body += line;
    }
    return out;
}

} // namespace ulsp::mcp
