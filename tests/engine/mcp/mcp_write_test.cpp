// The write tools: preview writes nothing and shows exactly the diff an apply
// writes; an edit adding parse errors is refused with the file untouched;
// rename refuses on unproven references; a file that drifted since indexing
// is refused. Plus the pure edit layer (apply, unified diff, error count).
#include "engine/edit/text_edit.hpp"
#include "mcp/tools/write_plan.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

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
        auto& host = session_->workspace("");
        const ulsp::core::SystemClock clock;
        const ulsp::mcp::ToolEnv env{
            host.latest(), repo(), ulsp::mcp::Deadline(clock, std::chrono::minutes{1}),
            nullptr,       &host,  {}};
        return ulsp::mcp::detail::commit(env, request);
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

TEST_F(EngineMcpWrite, ADriftedFileIsRefused) {
    ulsp::test::spit(repo() / "pkg/store.py", "# moved\n" + slurp(repo() / "pkg/store.py"));
    const auto r = call("edit_symbol", R"({"handle":"open_store","op":"delete","apply":true})");
    EXPECT_NE(r.text.find("status: refused"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("changed on disk since it was indexed"), std::string::npos) << r.text;
}

TEST_F(EngineMcpWrite, RenameRewritesProvenSitesAcrossFiles) {
    const auto r =
        call("rename", R"({"handle":"open_store","new_name":"make_store","apply":true})");
    EXPECT_NE(r.text.find("status: applied"), std::string::npos) << r.text;
    EXPECT_EQ(
        slurp(repo() / "pkg/service.py"),
        "from pkg.store import make_store\n\n\ndef serve():\n    store = make_store() or None\n"
        "    return store.get(\"k\")\n");
    EXPECT_NE(slurp(repo() / "pkg/store.py").find("def make_store():"), std::string::npos);
}

TEST_F(EngineMcpWrite, AWriteThatFailsMidwayNamesWhatItWrote) {
    auto request = two_files();
    ASSERT_EQ(request.files.size(), 2U);
    const std::string store = request.files[1].before;
    request.fault = [](const std::filesystem::path& path) {
        if (path.filename() == "store.py") {
            throw ulsp::core::IoError("test", "cannot replace store.py", "injected");
        }
    };
    const auto frame = commit(request);
    EXPECT_EQ(frame.status, "error");
    EXPECT_EQ(frame.summary, "open_store: wrote 1 of 2 files, then cannot replace store.py");
    EXPECT_NE(frame.body.find("written: pkg/service.py\nnot written: pkg/store.py\n"),
              std::string::npos)
        << frame.body;
    EXPECT_TRUE(slurp(repo() / "pkg/service.py").starts_with("# renamed\n"));
    EXPECT_EQ(slurp(repo() / "pkg/store.py"), store);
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

TEST_F(EngineMcpWrite, RenameRefusesOnCandidates) {
    const std::string before = slurp(repo() / "pkg/service.py");
    const auto r = call("rename", R"({"handle":"Store.get","new_name":"fetch","apply":true})");
    EXPECT_NE(r.text.find("status: refused"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("pkg/service.py:6"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("include_candidates"), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "pkg/service.py"), before);
    const auto forced =
        call("rename", R"({"handle":"Store.get","new_name":"fetch","include_candidates":true})");
    EXPECT_NE(forced.text.find("status: preview"), std::string::npos) << forced.text;
    EXPECT_NE(forced.text.find("+    return store.fetch(\"k\")"), std::string::npos) << forced.text;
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

} // namespace
