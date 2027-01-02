#include "engine/workspace/defaults.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>

namespace ulsp::test {
namespace {

class ChangeCoverage : public McpFixture {
protected:
    bool settled() { return !call("settle", R"({"timeout_ms":8000})").is_error; }

    std::uint64_t epoch() { return session_->workspace("").latest()->status().epoch; }

    ToolCall changes(std::uint64_t from) {
        return call("changes_since", R"({"epoch":)" + std::to_string(from) + "}");
    }
};

TEST_F(ChangeCoverage, OversizedTestsAreSelectedOrNamed) {
    spit(repo() / "pkg/coverage.py", "def coverage_target():\n    return 1\n");
    const std::string padding(workspace::max_index_bytes, '\n');
    spit(repo() / "data/dump.csv", "a,b\n1,2\n" + padding);
    spit(repo() / "pkg/tables.py", "TABLE = 1\n" + padding);
    spit(repo() / "pkg/big.rs", "pub fn table() { coverage_target(); }\n" + padding);
    const std::string test = "from pkg.coverage import coverage_target\n"
                             "def test_coverage():\n    assert coverage_target()\n";
    const std::string early = "tests/test_coverage_early.py";
    const std::string late = "tests/test_coverage_late.py";
    spit(repo() / early, test + padding);
    const std::string inline_test = "src/lib.rs";
    spit(repo() / inline_test, "#[test]\nfn checks_coverage() { coverage_target(); }\n" + padding);
    spit(repo() / ".gitignore", "/tests/test_coverage_ignored.py\n");
    spit(repo() / "tests/test_coverage_ignored.py", test + padding);
    spit(repo() / "tests/test_coverage_binary.py", std::string(1, '\0') + test + padding);
    start();
    const auto before = epoch();
    write_file(late, padding + test);
    ASSERT_TRUE(settled());
    EXPECT_EQ(epoch(), before);
    const auto result = run({"affected", "pkg/coverage.py", "--json"});
    EXPECT_EQ(result.exit, cli::Exit::verdict_false) << result.out << result.err;
    const auto data = result.json();
    const auto fields = data.root().require("data");
    const auto paths = fields.require("paths").elements();
    EXPECT_TRUE(std::ranges::any_of(paths, [&](const auto& path) {
        return path.as_string() == early;
    })) << result.out;
    EXPECT_TRUE(std::ranges::any_of(paths, [&](const auto& path) {
        return path.as_string() == inline_test;
    })) << result.out;
    EXPECT_FALSE(std::ranges::any_of(paths, [](const auto& path) {
        return path.as_string().ends_with("coverage_ignored.py") ||
               path.as_string().ends_with("coverage_binary.py");
    })) << result.out;
    EXPECT_TRUE(fields.require("sure").elements().empty()) << result.out;
    EXPECT_TRUE(std::ranges::any_of(paths, [&](const auto& path) {
        return path.as_string() == late;
    })) << result.out;
    EXPECT_TRUE(fields.require("test_files_over_limit").elements().empty()) << result.out;
    const auto mcp = call("impact", R"({"handles":["coverage_target"],"list":"tests"})");
    EXPECT_FALSE(mcp.is_error) << mcp.text;
    for (const auto* path : {"data/dump.csv", "pkg/tables.py"}) {
        EXPECT_EQ(mcp.text.find(path), std::string::npos) << mcp.text;
    }
    EXPECT_NE(mcp.text.find("not listed: pkg/big.rs is over the size limit"), std::string::npos)
        << mcp.text;
    EXPECT_NE(mcp.text.find(early), std::string::npos) << mcp.text;
    EXPECT_NE(mcp.text.find(late), std::string::npos) << mcp.text;
    std::string request = R"({"handles":["coverage_target"],"list":"tests","limit":1})";
    // The all-tests fallback selects the two indexed fixture tests too, before the named gap.
    const std::array rows{"- " + inline_test, std::string("- test/config.test.ts"), "- " + early,
                          std::string("- tests/test_service.py"),
                          "not fully searched: " + late + " (over 4 MiB)"};
    for (std::size_t page = 0; page < rows.size(); ++page) {
        const auto reply = call("impact", request);
        ASSERT_FALSE(reply.is_error) << reply.text;
        EXPECT_TRUE(reply.text.starts_with("status: partial\n")) << reply.text;
        EXPECT_EQ(reply.text.find("retry_after"), std::string::npos) << reply.text;
        for (const auto& row : rows) {
            EXPECT_EQ(reply.text.find("\n" + row + "\n") != std::string::npos, row == rows[page])
                << reply.text;
        }
        const auto next = reply.next();
        if (page + 1 == rows.size()) {
            EXPECT_TRUE(next.empty()) << reply.text;
        } else {
            ASSERT_EQ(next.size(), 1U) << reply.text;
            EXPECT_EQ(next.front().tool, "impact");
            request = next.front().arguments;
        }
    }
    fs::remove(repo() / late);
    events_->add(repo(), late);
    ASSERT_TRUE(settled());
    EXPECT_EQ(epoch(), before);
    EXPECT_EQ(call("impact", R"({"handles":["coverage_target"],"list":"tests"})").text.find(late),
              std::string::npos);
}

TEST_F(ChangeCoverage, DefaultImpactNamesInlineTestsBeyondThePrefix) {
    spit(repo() / "src/target.rs", "pub fn coverage_target() {}\n");
    const std::string padding(workspace::max_index_bytes, '\n');
    spit(repo() / "src/lib.rs", "fn caller() { coverage_target(); }\n" + padding +
                                    "#[test]\nfn checks_coverage() { caller(); }\n");
    spit(repo() / "src/unrelated.rs",
         "fn other() {}\n" + padding + "#[test]\nfn checks_other() { other(); }\n");
    start();
    const auto answer = call("impact", R"({"handles":["coverage_target"]})");
    ASSERT_FALSE(answer.is_error) << answer.text;
    EXPECT_TRUE(answer.text.starts_with("status: partial\n")) << answer.text;
    EXPECT_NE(answer.text.find("incomplete test coverage, over the 4 MiB index limit: src/lib.rs"),
              std::string::npos)
        << answer.text;
    EXPECT_EQ(answer.text.find("src/unrelated.rs"), std::string::npos) << answer.text;
    EXPECT_EQ(answer.text.find("possible: src/lib.rs"), std::string::npos) << answer.text;
}

TEST_F(ChangeCoverage, ExportTransitionsAreSignatureChanges) {
    const std::string path = "src/coverage.ts";
    const std::string local = "function coverageToggle() { return 1; }\n";
    spit(repo() / path, local);
    start();
    for (const bool reopen : {false, true}) {
        if (reopen) {
            auto& host = session_->workspace("");
            host.evict().get();
            std::atomic<int> extracted{0};
            on_extract_ = [&] { ++extracted; };
            const bool opened = settled();
            on_extract_ = {};
            ASSERT_TRUE(opened);
            EXPECT_EQ(extracted.load(), 0) << "the baseline must come from the checkpoint";
        }
        for (const auto& text :
             {"export " + local, local, local + "export { coverageToggle };\n", local}) {
            const auto before = epoch();
            write_file(path, text);
            ASSERT_TRUE(settled());
            const auto answer = changes(before);
            EXPECT_FALSE(answer.is_error) << answer.text;
            EXPECT_NE(answer.text.find(": 0 added, 0 removed, 1 signature, 0 body"),
                      std::string::npos)
                << answer.text;
            EXPECT_NE(answer.text.find("signature  function coverageToggle (src/coverage.ts:1)"),
                      std::string::npos)
                << answer.text;
        }
    }
    const auto before = epoch();
    write_file(path, local);
    ASSERT_TRUE(settled());
    EXPECT_NE(changes(before).text.find("0 definitions changed"), std::string::npos);
    write_file(path, local + "export { coverageToggle } from './other';\n");
    ASSERT_TRUE(settled());
    EXPECT_NE(changes(before).text.find("0 definitions changed"), std::string::npos);
    write_file(path, "function coverageToggle() { return 2; }\n");
    ASSERT_TRUE(settled());
    const auto body = changes(before);
    EXPECT_NE(body.text.find(": 0 added, 0 removed, 0 signature, 1 body"), std::string::npos)
        << body.text;
}

TEST_F(ChangeCoverage, UnknownOnlyImpactNamesOverLimitTestsAndOffersTheTestList) {
    spit(repo() / "tests/test_large.py", std::string(workspace::max_index_bytes + 1, '\n'));
    start();
    for (const std::string args :
         {R"({"diff":"--- a/bun.lock\n+++ b/bun.lock\n@@ -1 +1 @@\n-old\n+new\n"})",
          R"({"files_ranges":["bun.lock"]})"}) {
        const auto answer = call("impact", args);
        EXPECT_FALSE(answer.is_error) << answer.text;
        EXPECT_TRUE(answer.text.starts_with("status: partial\n")) << answer.text;
        EXPECT_NE(answer.text.find("tests/test_large.py"), std::string::npos) << answer.text;
        const auto next = answer.next();
        EXPECT_TRUE(std::ranges::any_of(next, [](const auto& entry) {
            return entry.tool == "impact" && entry.arguments.find("tests") != std::string::npos;
        })) << answer.text;
    }
}

TEST_F(ChangeCoverage, UnknownDiffContinuationIsBoundedAndPreservesShortDiffs) {
    start();
    for (const std::size_t size : {2048U, 2049U, 1000000U}) {
        std::string diff = "--- a/bun.lock\n+++ b/bun.lock\n@@ -1 +1 @@\n-old\n+";
        diff += std::string(size - diff.size() - 1, 'x') + "\n";
        const auto answer =
            call("impact", "{\"diff\":" + render::quote(diff) + R"(,"list":"tests","limit":1})");
        EXPECT_FALSE(answer.is_error) << answer.text.substr(0, 500);
        const auto next = answer.next();
        if (size <= 2048) {
            ASSERT_EQ(next.size(), 1U) << answer.text;
            const auto args = rpc::JsonDoc::parse(next.front().arguments);
            EXPECT_EQ(args.root().require("diff").as_string(), diff);
            EXPECT_TRUE(args.root().field("cursor").present());
        } else {
            EXPECT_TRUE(next.empty()) << answer.text.substr(0, 500);
            EXPECT_LT(answer.text.size(), 10000U);
        }
    }
}

} // namespace
} // namespace ulsp::test
