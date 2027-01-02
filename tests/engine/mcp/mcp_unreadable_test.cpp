// A directory that cannot be read, of a container's user say: nobody knows what is in there, so a
// write that would leave a use of the old name in it is refused, with the way out of that. It was
// applied without a word, and broke what was in there.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>
#include <unistd.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

class EngineMcpUnreadable : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        if (::geteuid() == 0) {
            GTEST_SKIP() << "root reads every directory";
        }
        spit(repo() / "till/open.ts", kOwn);
        spit(repo() / "till/desk.ts", kUser);
        spit(repo() / "shut/there.ts", kThere);
        fs::permissions(repo() / "shut", fs::perms::none);
        start();
    }

    void TearDown() override {
        std::error_code none;
        fs::permissions(repo() / "shut", fs::perms::owner_all, none);
    }

    /// `apply` with each of `arguments`, which end in no brace.
    ToolCall apply(const std::string& tool, const std::string& arguments,
                   const std::string& keep = {}) {
        return call(tool, "{" + arguments + (keep.empty() ? "" : R"(,"keep":[")" + keep + "\"]") +
                              R"(,"apply":true})");
    }

    void refused(const std::string& tool, const std::string& arguments, std::string_view may) {
        const auto r = apply(tool, arguments);
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_TRUE(has(r, "1 path cannot be read, and may " + std::string(may) +
                               "; nothing was "
                               "written\n"))
            << r.text;
        EXPECT_TRUE(has(r, "- shut/: cannot open directory 'shut/'")) << r.text;
        EXPECT_TRUE(has(r, "list it in keep")) << r.text;
        EXPECT_EQ(slurp(repo() / "till/open.ts"), kOwn);
        EXPECT_EQ(slurp(repo() / "till/desk.ts"), kUser);
        const auto preview = call(tool, "{" + arguments + "}");
        EXPECT_TRUE(preview.text.starts_with("status: preview\n")) << preview.text;
        EXPECT_TRUE(has(preview, ", so apply is refused\n")) << preview.text;
    }

    static constexpr auto kOwn = "export function openTill() {\n  function count() {\n"
                                 "    return 1;\n  }\n  return count();\n}\n\n"
                                 "export function lonelyTill() {\n  return 2;\n}\n";
    static constexpr auto kUser = "import { openTill } from './open';\n\nopenTill();\n";
    static constexpr auto kThere = "import { openTill } from '../till/open';\n\nopenTill();\n";
    static constexpr auto kRename = R"("handle":"openTill","new_name":"unlockTill")";
    static constexpr auto kDelete = R"("handle":"lonelyTill","op":"delete")";
    static constexpr auto kMove = R"("handle":"till/open.ts","new_name":"till/opened.ts")";
};

TEST_F(EngineMcpUnreadable, ARenameIsRefused) {
    refused("rename", kRename, "use the name");
}

TEST_F(EngineMcpUnreadable, SoIsADelete) {
    refused("edit_symbol", kDelete, "use it");
}

TEST_F(EngineMcpUnreadable, SoIsAMove) {
    refused("rename", kMove, "import it");
}

TEST_F(EngineMcpUnreadable, KeepPassesIt) {
    for (const auto& [tool, arguments] :
         {std::pair("rename", kRename), {"edit_symbol", kDelete}, {"rename", kMove}}) {
        const auto r = apply(tool, arguments, "shut/");
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    }
    EXPECT_EQ(slurp(repo() / "till/desk.ts"),
              "import { unlockTill } from './opened';\n\nunlockTill();\n");
}

// What changes no name, or one that no other file can see, asks nobody.
TEST_F(EngineMcpUnreadable, WhatNoOtherFileSeesIsWritten) {
    const auto inner = apply("rename", R"("handle":"till/open.ts:openTill.count",)"
                                       R"("new_name":"total")");
    EXPECT_TRUE(inner.text.starts_with("status: applied\n")) << inner.text;
    const auto body = apply("edit_symbol", R"("handle":"lonelyTill","op":"replace_body",)"
                                           R"("text":"export function lonelyTill() {\n)"
                                           R"(  return 3;\n}")");
    EXPECT_TRUE(body.text.starts_with("status: applied\n")) << body.text;
}

TEST_F(EngineMcpUnreadable, OnceItCanBeReadItIsRenamedToo) {
    fs::permissions(repo() / "shut", fs::perms::owner_all);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = apply("rename", kRename);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "shut/there.ts"),
              "import { unlockTill } from '../till/open';\n\nunlockTill();\n");
}

// A file in there may be who calls it, and it was listed as one that nothing uses.
TEST_F(EngineMcpUnreadable, WhatItMayUseIsNotUnreferenced) {
    write_file("till/sum.py", "def lonely():\n    return 1\n");
    write_file("till/Own.kt", "package till\n\nprivate fun inOneFile() = 3\n");
    const auto unused = [&] {
        EXPECT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
        return call("map", R"({"mode":"unreferenced"})");
    };
    const auto shut = unused();
    EXPECT_FALSE(has(shut, "- function lonely (")) << shut.text;
    EXPECT_TRUE(has(shut, "\nleft out: 1 more no edge reaches")) << shut.text;
    EXPECT_TRUE(has(shut, "- function inOneFile (till/Own.kt:3)")) << "no other file can name it\n"
                                                                   << shut.text;
    fs::permissions(repo() / "shut", fs::perms::owner_all);
    const auto open = unused();
    EXPECT_TRUE(has(open, "- function lonely (till/sum.py:1)")) << open.text;
}

// `ulsp affected` exits 1 on the same index: who runs the list would take it for every test.
TEST_F(EngineMcpUnreadable, ATestInThereIsSaidToBeMissingFromTheTestsToRun) {
    const auto tests = [&] { return call("impact", R"({"handles":["openTill"],"list":"tests"})"); };
    const auto shut = tests();
    EXPECT_TRUE(shut.text.starts_with("status: partial\n")) << shut.text;
    EXPECT_TRUE(has(shut, "; 1 path cannot be read: a test in there is not listed\n")) << shut.text;
    EXPECT_TRUE(has(shut, "\n- shut/: cannot open directory 'shut/'")) << shut.text;
    EXPECT_FALSE(has(shut, "retry_after")) << "no wait makes it more: " << shut.text;
    EXPECT_EQ(run({"affected", "till/open.ts"}).exit, ulsp::cli::Exit::verdict_false);
    fs::permissions(repo() / "shut", fs::perms::owner_all);
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto open = tests();
    EXPECT_TRUE(open.text.starts_with("status: ok\n")) << open.text;
    EXPECT_FALSE(has(open, "cannot be read")) << open.text;
}

TEST_F(EngineMcpUnreadable, StatusNamesItAndEveryAnswerCountsIt) {
    const auto status = call("status", "{}");
    EXPECT_TRUE(has(status, "\n  unreadable_paths:\n    shut/: cannot open directory 'shut/'"))
        << status.text;
    const auto r = call("relations", R"({"handle":"openTill"})");
    EXPECT_TRUE(has(r, " · 1 path could not be read, see status\n")) << r.text;
    EXPECT_TRUE(r.text.starts_with("status: ok\n")) << "no wait makes it more: " << r.text;
}

// One over the limit is in no index either.
TEST_F(EngineMcpUnreadable, AFileThatIsTooLargeIsNamedAsNotSearched) {
    spit(repo() / "till/large.ts", "openTill();\n" + std::string(std::size_t{5} << 20U, ' '));
    events_->add(repo(), "till/large.ts");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto r = call("structural_search", R"j({"pattern":"shutTill()","lang":"typescript"})j");
    EXPECT_TRUE(r.text.starts_with("status: partial\n")) << r.text;
    EXPECT_TRUE(has(r, "\n- till/large.ts: ")) << r.text;
}

// "0 matches in 0 of 2 files", and it was no word of the third.
TEST_F(EngineMcpUnreadable, AFileThatWasNeverReadIsNamedAsNotSearched) {
    spit(repo() / "till/hidden.ts", "import { openTill } from './open';\n\nopenTill();\n");
    fs::permissions(repo() / "till/hidden.ts", fs::perms::none);
    events_->add(repo(), "till/hidden.ts");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto search = [&](const std::string& pattern, const std::string& more) {
        return call("structural_search", "{\"pattern\":\"" + pattern + "\"," + more + "}");
    };
    const auto r = search("shutTill()", R"("lang":"typescript")");
    EXPECT_TRUE(r.text.starts_with("status: partial\nsummary: 0 matches in ")) << r.text;
    EXPECT_TRUE(has(r, "; 1 file was not searched\n")) << r.text;
    EXPECT_TRUE(has(r, "\nnot searched (1):\n- till/hidden.ts: ")) << r.text;
    for (const std::string other :
         {R"("lang":"typescript","paths":["till/desk.ts"])", R"("lang":"python")"}) {
        const auto none = search("shutTill()", other);
        EXPECT_TRUE(none.text.starts_with("status: ok\n")) << none.text;
    }
}

} // namespace
