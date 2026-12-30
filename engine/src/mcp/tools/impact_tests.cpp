#include "mcp/tools/impact_tests.hpp"

#include "engine/core/count.hpp"
#include "engine/index/affected.hpp"
#include "engine/render/affected.hpp"
#include "engine/workspace/config.hpp"
#include "mcp/tools/common.hpp"

#include <atomic>

namespace ulsp::mcp {

TestsToRun tests_to_run(const ToolEnv& env, std::span<const std::uint32_t> seeds,
                        const std::vector<indexer::GoneDefinition>& gone,
                        const std::vector<std::string>& unknown, const std::string& told,
                        std::size_t offset, std::size_t limit) {
    const auto& snap = *env.snap;
    TestsToRun out;
    indexer::AffectedAsk ask;
    ask.unknown = !unknown.empty();
    ask.gone = gone;
    ask.outside = indexer::outside_tests(snap, workspace::Config::load(env.root, ""));
    ask.threads = env.threads_to_use();
    std::atomic<bool> cut{false}; // the walk was told to stop, not that it ended late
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
    if (out.cut) {
        f.status = "partial";
        f.retry_after_s = 1;
    }
    f.summary = (tests.all ? "every test file (" + total + ")"
                           : core::counted(tests.files.size(), "test file")) +
                " to run, " + std::to_string(tests.sure.size()) +
                " of them tied to the change by proven edges";
    if (tests.all) {
        f.summary +=
            ": " + render::why_every_test(snap, unknown, tests.doubts, ask.outside.has_value());
    } else if (const auto most = render::most_tests(tests); !most.empty()) {
        f.summary += "; " + most;
    }
    f.body = told + "tests (" + total + "; the first " + std::to_string(tests.sure.size()) +
             " are proven, the nearest first):\n";
    auto page = detail::page(tests.files.size(), offset, limit);
    for (std::size_t i = page.begin; i < page.end; ++i) {
        const std::string line = "- " + tests.files[i] + "\n";
        if (!page.takes(i, f, line)) {
            break;
        }
        f.body += line;
    }
    if (page.next_cursor) {
        f.body += "- ... " + std::to_string(tests.files.size() - page.end) +
                  (out.cut ? " more (the deadline cut the search: ask again, without a cursor)\n"
                           : " more (the same call with cursor " +
                                 render::quote(*page.next_cursor) + ")\n");
        if (!out.cut) {
            out.next_cursor = std::move(page.next_cursor);
        }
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
