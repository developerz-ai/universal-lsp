// The calls an answer offers next, made as they stand. Two checkouts of one repository
// have the same handles, so a call that leaves out which checkout it is about answers for
// the other one, or writes to it: each is followed in the second while the session's own
// is the first, and the first must come out untouched.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ulsp::test::slurp;
using ulsp::test::ToolCall;

class EngineMcpNext : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        fs::copy(repo(), second_dir(), fs::copy_options::recursive);
        start();
        const auto settled = call("settle", in_project(second(), R"("timeout_ms":8000)"));
        ASSERT_FALSE(settled.is_error) << settled.text;
    }

    fs::path second_dir() const { return scratch_.path() / "second"; }

    // canonical(): Windows can hand the temp dir out as an 8.3 short name.
    fs::path second() const { return fs::canonical(second_dir()); }

    static std::map<std::string, std::string> files(const fs::path& root) {
        std::map<std::string, std::string> out;
        for (const auto& entry : fs::recursive_directory_iterator(root)) {
            if (entry.is_regular_file()) {
                out[entry.path().lexically_relative(root).generic_string()] = slurp(entry.path());
            }
        }
        return out;
    }

    /// Asks `tool` about the second checkout, then makes every call it offers. Returns
    /// how many it offered.
    std::size_t follow(const std::string& tool, const std::string& members) {
        const ToolCall answer = call(tool, in_project(second(), members));
        EXPECT_FALSE(answer.is_error) << tool << " " << members << "\n" << answer.text;
        const auto offered = answer.next();
        for (const auto& next : offered) {
            const auto arguments = ulsp::rpc::JsonDoc::parse(next.arguments);
            const auto project = arguments.root().field("projectPath");
            EXPECT_TRUE(project.present()) << tool << " offers " << next.tool << next.arguments;
            if (project.present()) {
                EXPECT_EQ(project.as_string(), ulsp::core::path_to_utf8(second()));
            }
            const ToolCall followed = call(next.tool, next.arguments);
            EXPECT_FALSE(followed.is_error)
                << tool << " offers " << next.tool << next.arguments << "\nwhich answers\n"
                << followed.text;
        }
        return offered.size();
    }

    std::string epoch() {
        const auto text = call("search", in_project(second(), R"("query":"serve")")).text;
        const auto at = text.find("index: epoch ") + 13;
        return text.substr(at, text.find(' ', at) - at);
    }
};

struct Asked {
    std::string tool;
    std::string members;
};

TEST_F(EngineMcpNext, EveryCallOfferedIsAcceptedAndNamesItsCheckout) {
    const auto first = files(repo());
    const auto untouched = files(second());
    const std::string diff = R"(--- a/pkg/store.py\n+++ b/pkg/store.py\n@@ -6,2 +6,2 @@\n)"
                             R"(-def open_store():\n+def open_store(a):\n     return Store()\n)";
    for (const Asked& asked : std::vector<Asked>{
             {"explore", R"("query":"open_store")"},
             {"explore", R"("query":"zzqqxx")"},
             {"search", R"("query":"store","limit":1)"},
             {"search", R"("query":"open_store","kind":"class")"},
             {"symbol", R"("handle":"open_store")"},
             {"symbol", R"("handle":"open_stor")"},
             {"symbol", R"("handle":"open_stor","file":"pkg/store.py")"},
             {"symbol", R"("file":"no/such.py")"},
             {"relations", R"("handle":"open_store","direction":"references","limit":1)"},
             {"relations", R"("handle":"open_stor")"},
             {"impact", R"("handles":["open_store"],"limit":1)"},
             {"impact", R"("handles":["open_stor","serve"])"},
             {"impact", R"("limit":1,"diff":")" + diff + '"'},
             {"path", R"("from":"open_store","to":"serve")"},
             {"path", R"("from":"serv","to":"open_store")"},
             {"map", ""},
             {"structural_search", R"x("pattern":"serve_nothing($X)","lang":"python")x"},
             {"trace_to_symbols", R"("trace":"  File \"pkg/store.py\", line 7, in open_store")"},
             {"rename", R"("handle":"open_stor","new_name":"make_store","apply":true)"},
             {"edit_symbol", R"("handle":"open_stor","op":"delete","apply":true)"},
         }) {
        EXPECT_NE(follow(asked.tool, asked.members), 0U)
            << asked.tool << " " << asked.members << " offers nothing";
    }
    EXPECT_EQ(files(repo()), first);
    EXPECT_EQ(files(second()), untouched) << "a near miss is only ever offered as a preview";
}

// The wire is UTF-8; a path read in Windows' code page would be another directory, and an
// edit would make a new file there.
TEST_F(EngineMcpNext, AProjectPathAndAFileNameAreUtf8) {
    const auto root = scratch_.path() / ulsp::core::path_from_utf8("caf\xc3\xa9 \xe6\x97\xa5");
    const auto file = root / ulsp::core::path_from_utf8("na\xc3\xafve.py");
    ulsp::test::spit(file, "def greeting():\n    return 1\n");
    const auto edited = call(
        "edit_symbol",
        in_project(
            root,
            R"("handle":"greeting","op":"replace_body","text":"def greeting():\n    return 2","apply":true)"));
    EXPECT_NE(edited.text.find("status: applied"), std::string::npos) << edited.text;
    EXPECT_NE(edited.text.find("na\xc3\xafve.py"), std::string::npos) << edited.text;
    EXPECT_EQ(slurp(file), "def greeting():\n    return 2\n");
    const auto entries = std::distance(fs::directory_iterator(root), fs::directory_iterator());
    EXPECT_LE(entries, 2) << "the file and .ulsp";
}

TEST_F(EngineMcpNext, APreviewsApplyWritesTheCheckoutItWasOf) {
    const auto first = files(repo());
    ASSERT_EQ(follow("rename", R"("handle":"open_store","new_name":"make_store")"), 1U);
    EXPECT_NE(slurp(second() / "pkg/store.py").find("def make_store():"), std::string::npos);
    EXPECT_EQ(files(repo()), first);

    events_->add(second(), "pkg/store.py");
    events_->add(second(), "pkg/service.py");
    ASSERT_FALSE(call("settle", in_project(second(), R"("timeout_ms":8000)")).is_error);
    const auto since = epoch();
    ASSERT_EQ(follow("edit_symbol",
                     R"("handle":"serve","op":"replace_signature","text":"def serve(port=1):")"),
              1U);
    EXPECT_NE(slurp(second() / "pkg/service.py").find("def serve(port=1):"), std::string::npos)
        << slurp(second() / "pkg/service.py");
    EXPECT_EQ(files(repo()), first);

    events_->add(second(), "pkg/service.py");
    ASSERT_FALSE(call("settle", in_project(second(), R"("timeout_ms":8000)")).is_error);
    EXPECT_NE(follow("changes_since", R"("epoch":)" + since), 0U) << "the changed signature";
}

} // namespace
