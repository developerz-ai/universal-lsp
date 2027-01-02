// The write tools: preview writes nothing and shows exactly the diff an apply
// writes; an edit adding parse errors is refused with the file untouched; a file
// that drifted since indexing is refused. What rename and a delete do about uses
// that are not proven: mcp_write_guard_test.cpp. Plus the pure edit layer (apply,
// unified diff, error count).
#include "../../analysis/endless_text.hpp"
#include "../../analysis/held_clock.hpp"
#include "engine/edit/text_edit.hpp"
#include "engine/index/queries.hpp"
#include "mcp/tools/rename_symbol.hpp"
#include "mcp/tools/write_plan.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace {

using ulsp::edit::TextEdit;
using ulsp::test::slurp;

std::string body_of(const std::string& text) {
    const auto start = text.find("\n\n");
    const auto end = text.rfind("\nnext: ");
    return text.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

/// What a tool is given, for a call into one with a fault in it.
ulsp::mcp::ToolEnv env_of(ulsp::session::Session& session, const std::filesystem::path& root) {
    static const ulsp::core::SystemClock clock;
    auto& host = session.workspace("");
    return {host.latest(), root,  ulsp::mcp::Deadline(clock, std::chrono::minutes{1}),
            nullptr,       &host, {}};
}

class EngineMcpWrite : public ulsp::test::McpFixture {
protected:
    void SetUp() override { start(); }

    /// An apply over pkg/service.py, then pkg/store.py.
    ulsp::mcp::detail::WriteRequest two_files() {
        ulsp::mcp::detail::WriteRequest request;
        request.tool = "rename";
        request.target = "open_store";
        request.apply = true;
        const auto& indexed = session_->workspace("").latest()->files();
        for (std::uint32_t i = 0; i < indexed.size(); ++i) {
            const auto& path = indexed[i]->path;
            if (path == "pkg/service.py" || path == "pkg/store.py") {
                request.files.push_back({i, slurp(repo() / path), {{0, 0, "# renamed\n"}}});
            }
        }
        return request;
    }

    ulsp::render::Frame commit(const ulsp::mcp::detail::WriteRequest& request) {
        return ulsp::mcp::detail::commit(env_of(*session_, repo()), request);
    }
};

TEST_F(EngineMcpWrite, PreviewEqualsApplyAndOnlyApplyWrites) {
    const std::string original = slurp(repo() / "pkg/store.py");
    const std::string args =
        R"({"handle":"open_store","op":"replace_body","text":"def open_store():\n    return Store()  # shared"})";
    const auto preview = call("edit_symbol", args);
    EXPECT_FALSE(preview.is_error) << preview.text;
    EXPECT_NE(preview.text.find("status: preview"), std::string::npos) << preview.text;
    EXPECT_NE(preview.text.find("+    return Store()  # shared"), std::string::npos)
        << preview.text;
    EXPECT_EQ(slurp(repo() / "pkg/store.py"), original);

    const auto applied = call("edit_symbol", args.substr(0, args.size() - 1) + R"(,"apply":true})");
    EXPECT_NE(applied.text.find("status: applied"), std::string::npos) << applied.text;
    EXPECT_EQ(body_of(preview.text), body_of(applied.text));
    EXPECT_EQ(slurp(repo() / "pkg/store.py"),
              "class Store:\n    def get(self, key):\n        return key\n\n\n"
              "def open_store():\n    return Store()  # shared\n");
}

TEST_F(EngineMcpWrite, AnEditAddingParseErrorsIsRefusedAndTheFileUntouched) {
    const std::string original = slurp(repo() / "src/config.ts");
    const auto r = call(
        "edit_symbol",
        R"({"handle":"defaults","op":"replace_body","text":"export function defaults( {","apply":true})");
    EXPECT_FALSE(r.is_error) << r.text;
    EXPECT_NE(r.text.find("status: refused"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("parse errors"), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "src/config.ts"), original);
}

TEST_F(EngineMcpWrite, InsertAndDeleteKeepWholeLines) {
    const auto ins =
        call("edit_symbol",
             R"({"handle":"greet","op":"insert_after","text":"\nfunc bye() {}","apply":true})");
    EXPECT_NE(ins.text.find("status: applied"), std::string::npos) << ins.text;
    EXPECT_NE(slurp(repo() / "go/main.go").find("}\n\nfunc bye() {}\n\nfunc main()"),
              std::string::npos)
        << slurp(repo() / "go/main.go");
    const auto del = call("edit_symbol", R"({"handle":"log","op":"delete"})");
    EXPECT_NE(del.text.find("-export function log(message: string): void {"), std::string::npos)
        << del.text;
}

// No event told of the save. A preview is of what is known, and says that this is not on the disk
// any more; a write asks the disk first.
TEST_F(EngineMcpWrite, ADriftedFileIsRefusedInAPreviewAndTakenInForAWrite) {
    ulsp::test::spit(repo() / "pkg/store.py", "# moved\n" + slurp(repo() / "pkg/store.py"));
    const std::string edit =
        R"({"handle":"open_store","op":"replace_body","text":"def open_store():\n    return Store()  # shared")";
    const auto r = call("edit_symbol", edit + "}");
    EXPECT_NE(r.text.find("status: refused"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("changed on disk since it was indexed"), std::string::npos) << r.text;
    const auto applied = call("edit_symbol", edit + R"(,"apply":true})");
    EXPECT_NE(applied.text.find("status: applied"), std::string::npos) << applied.text;
    const auto now = slurp(repo() / "pkg/store.py");
    EXPECT_TRUE(now.starts_with("# moved\nclass Store:\n")) << now;
    EXPECT_NE(now.find("def open_store():\n    return Store()  # shared\n"), std::string::npos)
        << now;
}

TEST_F(EngineMcpWrite, RenameRewritesProvenSitesAcrossFiles) {
    const auto r =
        call("rename", R"({"handle":"open_store","new_name":"make_store","apply":true})");
    EXPECT_NE(r.text.find("status: applied"), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "pkg/service.py"),
              "from pkg.store import make_store\n\n\ndef serve(store=None):\n"
              "    store = store or make_store()\n"
              "    return store.get(\"k\")\n");
    EXPECT_NE(slurp(repo() / "pkg/store.py").find("def make_store():"), std::string::npos);
}

// Half a rename is worse than none: a definition with its new name, and its users without.
TEST_F(EngineMcpWrite, AWriteThatFailsMidwayPutsBackWhatItWrote) {
    auto request = two_files();
    ASSERT_EQ(request.files.size(), 2U);
    request.fault = [](const std::filesystem::path& path) {
        if (path.filename() == "store.py") {
            throw ulsp::core::IoError("test", "cannot replace store.py", "injected");
        }
    };
    const auto frame = commit(request);
    EXPECT_EQ(frame.status, "error");
    EXPECT_EQ(frame.summary, "open_store: nothing was written: cannot replace store.py");
    EXPECT_NE(frame.body.find("retry: after the fix, same call\n"), std::string::npos)
        << frame.body;
    EXPECT_EQ(slurp(repo() / "pkg/service.py"), request.files[0].before);
    EXPECT_EQ(slurp(repo() / "pkg/store.py"), request.files[1].before);
}

// The caller sends the call again once the disk is right, and by then it may be another plan.
TEST_F(EngineMcpWrite, AWriteThatFailedIsStillHeldAgainstItsPreview) {
    ulsp::mcp::SessionState session;
    auto env = env_of(*session_, repo());
    env.session = &session;
    auto request = two_files();
    ASSERT_EQ(request.files.size(), 2U);
    request.apply = false;
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "preview");
    request.apply = true;
    request.fault = [](const std::filesystem::path& path) {
        throw ulsp::core::IoError("test", "cannot replace " + path.filename().string(), "injected");
    };
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "error");
    request.fault = {};
    request.files[0].edits = {{0, 0, "# another\n"}};
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "refused");
    EXPECT_EQ(slurp(repo() / "pkg/service.py"), request.files[0].before);
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "applied");
}

// A place that `keep` names was a mention when it was shown, and is an import by the time the call
// is applied: with that edit left out it is still the call that was shown.
TEST_F(EngineMcpWrite, TheSameKeepIsTheSameCallWhateverStandsThereSince) {
    ulsp::mcp::SessionState session;
    auto env = env_of(*session_, repo());
    env.session = &session;
    auto request = two_files();
    ASSERT_EQ(request.files.size(), 2U);
    request.again = {"rename", {{"handle", "\"pkg\""}, {"keep", R"(["pkg/service.py:9"])"}}};
    request.apply = false;
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "preview");
    request.apply = true;
    request.keeps_edits = true;
    request.files[1].edits = {{0, 0, "# another\n"}};
    const auto frame = ulsp::mcp::detail::commit(env, request);
    EXPECT_EQ(frame.status, "refused") << frame.summary;
    EXPECT_EQ(slurp(repo() / "pkg/store.py"), request.files[1].before);
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "applied");
}

// The client gave up: what it was never shown counted as shown, and what it heard nothing of was
// written.
TEST_F(EngineMcpWrite, ACallThatWasCancelledShowsNothingAndWritesNothing) {
    static const ulsp::core::SystemClock clock;
    ulsp::mcp::SessionState session;
    auto env = env_of(*session_, repo());
    env.session = &session;
    auto request = two_files();
    ASSERT_EQ(request.files.size(), 2U);
    request.apply = false;
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "preview");
    request.files[0].edits = {{0, 0, "# another\n"}};
    std::stop_source gone;
    gone.request_stop();
    auto cancelled = env_of(*session_, repo());
    cancelled.session = &session;
    cancelled.deadline = ulsp::mcp::Deadline(clock, std::chrono::minutes{1}, gone.get_token());
    EXPECT_THROW(static_cast<void>(ulsp::mcp::detail::commit(cancelled, request)),
                 ulsp::core::Cancelled);
    request.apply = true;
    EXPECT_THROW(static_cast<void>(ulsp::mcp::detail::commit(cancelled, request)),
                 ulsp::core::Cancelled);
    EXPECT_EQ(slurp(repo() / "pkg/service.py"), request.files[0].before);
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "refused");
    EXPECT_EQ(ulsp::mcp::detail::commit(env, request).status, "applied");
}

// It was to hold what it held, so its text says nothing of whether it was written.
TEST_F(EngineMcpWrite, AnEditThatFailedIsNotAppliedThoughTheFileReadsAsPlanned) {
    auto request = two_files();
    ASSERT_EQ(request.files.size(), 2U);
    request.files.erase(request.files.begin());
    request.files[0].edits = {{0, 1, request.files[0].before.substr(0, 1)}};
    request.fault = [](const std::filesystem::path& path) {
        throw ulsp::core::IoError("test", "cannot replace " + path.filename().string(), "injected");
    };
    const auto frame = commit(request);
    EXPECT_EQ(frame.status, "error");
    EXPECT_EQ(frame.summary, "open_store: nothing was written: cannot replace store.py");
}

#if !defined(_WIN32)
TEST_F(EngineMcpWrite, AWriteThatCannotStageItsLastFileWritesNone) {
    const auto request = two_files();
    ASSERT_EQ(request.files.size(), 2U);
    const auto store = repo() / "pkg/store.py";
    std::filesystem::remove(store);
    std::filesystem::create_symlink("store.py", store); // a loop: names no file
    const auto frame = commit(request);
    EXPECT_EQ(frame.status, "error");
    EXPECT_NE(frame.summary.find("nothing was written"), std::string::npos) << frame.summary;
    EXPECT_NE(frame.summary.find("store.py"), std::string::npos) << frame.summary;
    EXPECT_EQ(slurp(repo() / "pkg/service.py"), request.files[0].before);
}
#endif

class EngineMcpStoppedRename : public ulsp::test::McpFixture {};

// One user cannot go back: it has the new name, and the definition, which is written last, the old
// one. So the same call finds the symbol, and does the rest.
TEST_F(EngineMcpStoppedRename, NamesWhatIsWrittenAndTheSameCallDoesTheRest) {
    ulsp::test::spit(repo() / "desk/a.py", "def load(x):\n    return x\n");
    const std::string use = "from desk.a import load\n\nload(1)\n";
    const std::string used = "from desk.a import fetch\n\nfetch(1)\n";
    ulsp::test::spit(repo() / "desk/b.py", use);
    ulsp::test::spit(repo() / "desk/c.py", use);
    start();
    ulsp::mcp::detail::RenameParams params;
    params.new_name = "fetch";
    params.apply = true;
    bool stopped = false;
    params.fault = [&](const std::filesystem::path& path) {
        const auto name = path.filename();
        stopped = stopped || name == "a.py";
        if (name == "a.py" || (stopped && name == "b.py")) {
            throw ulsp::core::IoError("test", "cannot replace " + name.string(), "injected");
        }
    };
    const auto env = env_of(*session_, repo());
    const auto rows = ulsp::indexer::resolve_symbol(*env.snap, "desk/a.py:load");
    ASSERT_EQ(rows.size(), 1U);
    const auto frame = ulsp::mcp::detail::rename_symbol(env, params, rows.front());
    EXPECT_EQ(frame.status, "error");
    EXPECT_NE(frame.summary.find("stopped half way, and 1 of 3 files could not be put back: "
                                 "cannot replace a.py"),
              std::string::npos)
        << frame.summary;
    EXPECT_NE(frame.body.find("written, and not put back (1), every other file is as it was:\n"
                              "- desk/b.py  cannot replace b.py; a copy is kept in "),
              std::string::npos)
        << frame.body;
    EXPECT_EQ(slurp(repo() / "desk/b.py"), used);
    EXPECT_EQ(slurp(repo() / "desk/c.py"), use);

    const auto rest =
        call("rename", R"({"handle":"desk/a.py:load","new_name":"fetch","apply":true})");
    EXPECT_TRUE(rest.text.starts_with("status: applied\n")) << rest.text;
    EXPECT_EQ(slurp(repo() / "desk/a.py"), "def fetch(x):\n    return x\n");
    EXPECT_EQ(slurp(repo() / "desk/b.py"), used);
    EXPECT_EQ(slurp(repo() / "desk/c.py"), used);
}

// The file of a public class of Java goes along by the same steps as one that is moved by its path,
// and the same is said of it.
TEST_F(EngineMcpStoppedRename, AFileThatGoesAlongAndSomebodyElseHasMoved) {
    ulsp::test::spit(repo() / "shop/Till.java", "package shop;\npublic class Till {}\n");
    ulsp::test::spit(repo() / "web/Use.java",
                     "package web;\nimport shop.Till;\nclass Use { Till till; }\n");
    start();
    ulsp::mcp::detail::RenameParams params;
    params.new_name = "Chest";
    params.apply = true;
    params.fault = [&](const std::filesystem::path& path) {
        if (path.filename() == "Use.java" && std::filesystem::exists(repo() / "shop/Till.java")) {
            std::filesystem::rename(repo() / "shop/Till.java", repo() / "shop/Old.java");
        }
    };
    const auto env = env_of(*session_, repo());
    const auto rows = ulsp::indexer::resolve_symbol(*env.snap, "shop/Till.java:Till");
    ASSERT_EQ(rows.size(), 1U);
    const auto frame = ulsp::mcp::detail::rename_symbol(env, params, rows.front());
    EXPECT_EQ(frame.status, "error") << frame.summary;
    EXPECT_NE(frame.summary.find("; somebody else moved or removed 1 old file meanwhile"),
              std::string::npos)
        << frame.summary;
    EXPECT_NE(frame.body.find("- shop/Till.java  it is at shop/Old.java now, and at "
                              "shop/Chest.java\n"),
              std::string::npos)
        << frame.body;
    EXPECT_EQ(slurp(repo() / "shop/Chest.java"), "package shop;\npublic class Chest {}\n");
    EXPECT_EQ(slurp(repo() / "web/Use.java"),
              "package web;\nimport shop.Chest;\nclass Use { Chest till; }\n");
}

/// Its files are there before the index is built.
class EngineMcpCppWrite : public ulsp::test::McpFixture {};

TEST_F(EngineMcpCppWrite, RenameTakesACppFunctionsDeclarationAndDefinitionTogether) {
    ulsp::test::spit(repo() / "eng/wheel.hpp", "#pragma once\nint spin(int turns);\n");
    ulsp::test::spit(repo() / "eng/wheel.cpp",
                     "#include \"wheel.hpp\"\nint spin(int n) { return n; }\n");
    ulsp::test::spit(repo() / "eng/car.cpp",
                     "#include \"wheel.hpp\"\nint drive() { return spin(1); }\n");
    start();
    const auto r = call("rename", R"({"handle":"spin","new_name":"turn","apply":true})");
    EXPECT_FALSE(r.is_error) << r.text;
    for (const char* file : {"eng/wheel.hpp", "eng/wheel.cpp", "eng/car.cpp"}) {
        const auto text = slurp(repo() / file);
        EXPECT_EQ(text.find("spin"), std::string::npos) << text << r.text;
        EXPECT_NE(text.find("turn("), std::string::npos) << text;
    }
}

/// `near` calls the definition, `far` the declaration: one callee.
TEST_F(EngineMcpCppWrite, AWalkListsACppFunctionOnce) {
    ulsp::test::spit(repo() / "eng/wheel.hpp", "#pragma once\nint spin(int turns);\nint near();\n");
    ulsp::test::spit(repo() / "eng/wheel.cpp", "#include \"wheel.hpp\"\n"
                                               "int spin(int n) { return n; }\n"
                                               "int near() { return spin(1); }\n");
    ulsp::test::spit(repo() / "eng/car.cpp", "#include \"wheel.hpp\"\n"
                                             "int far() { return spin(2); }\n"
                                             "int root() { return near() + far(); }\n");
    start();
    const auto r = call("relations", R"({"handle":"root","direction":"callees","depth":2})");
    const auto first = r.text.find("spin");
    ASSERT_NE(first, std::string::npos) << r.text;
    std::size_t rows = 0;
    for (std::size_t at = 0; (at = r.text.find(" spin ", at)) != std::string::npos; ++at) {
        ++rows;
    }
    EXPECT_EQ(rows, 1U) << r.text;
}

TEST_F(EngineMcpWrite, RenameRejectsABadName) {
    const auto r = call("rename", R"({"handle":"open_store","new_name":"1bad"})");
    EXPECT_TRUE(r.is_error);
    EXPECT_NE(r.text.find("not a new identifier"), std::string::npos) << r.text;
}

TEST(EngineEditText, ApplyAndDiffAgree) {
    const std::string before = "a\nb\nc\nd\ne\nf\ng\nh\ni\nj\nk\n";
    const std::vector<TextEdit> edits{{2, 3, "B"}, {18, 19, "J"}};
    EXPECT_EQ(ulsp::edit::apply_edits(before, edits), "a\nB\nc\nd\ne\nf\ng\nh\ni\nJ\nk\n");
    EXPECT_EQ(ulsp::edit::unified_diff("x.txt", before, edits),
              "--- a/x.txt\n+++ b/x.txt\n"
              "@@ -1,5 +1,5 @@\n a\n-b\n+B\n c\n d\n e\n"
              "@@ -7,5 +7,5 @@\n g\n h\n i\n-j\n+J\n k\n");
}

TEST(EngineEditText, DiffMergesNearbyEditsAndCountsInsertedLines) {
    const std::string before = "1\n2\n3\n4\n5\n";
    EXPECT_EQ(ulsp::edit::unified_diff("f", before, {{2, 2, "x\ny\n"}, {6, 8, ""}}),
              "--- a/f\n+++ b/f\n@@ -1,5 +1,6 @@\n 1\n-2\n+x\n+y\n+2\n 3\n-4\n 5\n");
    EXPECT_EQ(ulsp::edit::unified_diff("f", before, {}), "");
    EXPECT_EQ(ulsp::edit::unified_diff("f", "", {{0, 0, "new\n"}}),
              "--- a/f\n+++ b/f\n@@ -0,0 +1,1 @@\n+new\n");
}

TEST(EngineEditText, OverlappingEditsAreABug) {
    EXPECT_THROW((void)ulsp::edit::apply_edits("abcdef", {{0, 3, "x"}, {2, 4, "y"}}),
                 ulsp::core::InvariantError);
    EXPECT_THROW((void)ulsp::edit::apply_edits("abc", {{2, 9, "x"}}), ulsp::core::InvariantError);
}

TEST(EngineEditText, SyntaxErrorsAreCounted) {
    const auto* ts = ulsp::analysis::parse::LanguageRegistry::builtin().find("typescript");
    ASSERT_NE(ts, nullptr);
    EXPECT_EQ(ulsp::edit::syntax_error_count(*ts, "const a = 1;\n"), 0U);
    EXPECT_GT(ulsp::edit::syntax_error_count(*ts, "const a = (1;\nfunction ( {\n"), 0U);
}

TEST(EngineEditText, ATextWithoutAnEndIsSaidToTakeTooLong) {
    const auto* tsx = ulsp::analysis::parse::LanguageRegistry::builtin().find("tsx");
    ASSERT_NE(tsx, nullptr);
    const ulsp::analysis::test::HeldClock clock(std::chrono::milliseconds{10});
    EXPECT_THROW((void)ulsp::edit::syntax_error_count(*tsx, ulsp::analysis::test::endless_tsx()),
                 ulsp::core::BudgetExceeded);
}

// The parser takes a suite with nothing in it, and Python does not.
TEST(EngineEditText, AnEmptySuiteOfPythonIsASyntaxError) {
    const auto* python = ulsp::analysis::parse::LanguageRegistry::builtin().find("python");
    ASSERT_NE(python, nullptr);
    for (const auto& [text, errors] : std::vector<std::pair<std::string, std::size_t>>{
             {"def f():\n    return 1\n", 0},
             {"def f(): return 1\n", 0},
             {"class A: ...\n", 0},
             {"def f():\n    \"\"\"Doc.\"\"\"\n", 0},
             {"def f():\n", 1},
             {"def f():\n    # nothing yet\n", 1},
             {"class A:\n    def f(self):\n    x = 1\n", 1},
             {"if a:\nb = 1\n", 1}}) {
        EXPECT_EQ(ulsp::edit::syntax_error_count(*python, text), errors) << text;
    }
}

} // namespace
