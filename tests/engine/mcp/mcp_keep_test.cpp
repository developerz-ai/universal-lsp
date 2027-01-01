// `keep`, the places a caller has read and wants left as they are. Every use there stays, a proven
// one too, and an entry that names none is refused: ignored, it let the write change the very lines
// that were to stay.
#include "engine/core/path_encoding.hpp"
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

class EngineMcpKeep : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        spit(repo() / "desk/a.py", kOwner);
        spit(repo() / "desk/b.py", "def save():\n    return 1\n");
        spit(repo() / "desk/main.py", kGuessed);
        spit(repo() / "desk/user.py", kUser);
        spit(repo() / "old/legacy.py", kUser);
        start();
    }

    static std::string list(const std::vector<std::string>& places) {
        std::string out;
        for (const auto& place : places) {
            out += (out.empty() ? "" : ",") + ulsp::render::quote(place);
        }
        return R"("keep":[)" + out + "]";
    }

    /// What `load` means there is not proven, and `allow_heuristic` takes it.
    ToolCall load(const std::vector<std::string>& keep) {
        return call("rename", R"({"handle":"desk/a.py:A.load","new_name":"fetch",)"
                              R"("allow_heuristic":true,"apply":true,)" +
                                  list(keep) + "}");
    }

    ToolCall save(const std::string& more) {
        return call("rename", R"({"handle":"desk/b.py:save","new_name":"store")" + more + "}");
    }

    static constexpr auto kOwner = "class A:\n    def load(self):\n        return 1\n";
    static constexpr auto kGuessed = "def go(x, y):\n    x.load()\n    return y.load()\n";
    static constexpr auto kUser = "from desk.b import save\n\nsave()\n";
};

TEST_F(EngineMcpKeep, AnEntryWhereNoUseIsIsRefusedAndNamed) {
    for (const std::string wrong :
         {"desk/main.py:2:7", "desk/main.py:2-3", "desk/main.py:1", "mian.py",
          "desk/a.py", // the definition is no use, and is what is renamed
          "/elsewhere/desk/main.py"}) {
        for (const bool alone : {true, false}) {
            std::vector<std::string> keep{wrong};
            if (!alone) {
                keep.emplace_back("desk/main.py:2");
            }
            const auto r = load(keep);
            EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
            EXPECT_TRUE(has(r, "no use of it there (1):\n- " + ulsp::render::quote(wrong) + "\n"))
                << r.text;
            EXPECT_EQ(slurp(repo() / "desk/main.py"), kGuessed) << wrong;
            EXPECT_EQ(slurp(repo() / "desk/a.py"), kOwner) << wrong;
        }
    }
}

TEST_F(EngineMcpKeep, AFileIsNamedAsEveryOtherArgumentNamesIt) {
    const auto root = std::filesystem::canonical(repo());
    const std::vector<std::string> places{"./desk/main.py", "desk/", ".",
                                          ulsp::core::path_to_utf8(root / "desk/main.py")};
    for (const auto& place : places) {
        const auto r = load({place});
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << place << "\n" << r.text;
        EXPECT_EQ(slurp(repo() / "desk/main.py"), kGuessed) << place;
        EXPECT_NE(slurp(repo() / "desk/a.py").find("def fetch(self)"), std::string::npos) << place;
        write_file("desk/a.py", kOwner);
    }
}

TEST_F(EngineMcpKeep, AProvenUseStaysToo) {
    const auto r = save(R"(,"apply":true,"keep":["old/","desk/user.py:3"])");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "desk/b.py"), "def store():\n    return 1\n");
    EXPECT_EQ(slurp(repo() / "old/legacy.py"), kUser);
    EXPECT_EQ(slurp(repo() / "desk/user.py"), "from desk.b import store\n\nsave()\n");
    // They name nothing now, and the answer does not hide it.
    EXPECT_TRUE(has(r, "kept as they are: 3\nproven uses among them, which still say `save` (3):\n"
                       "- desk/user.py:3  save()\n- old/legacy.py:1  from desk.b import save\n"
                       "- old/legacy.py:3  save()\n"))
        << r.text;
}

// A definition is no use: left behind, it would override nothing.
TEST_F(EngineMcpKeep, WhatOverridesItIsRenamedAllTheSame) {
    write_file("old/sub.py", "from desk.a import A\n\n\nclass B(A):\n    def load(self):\n"
                             "        return 2\n");
    const auto r = load({"desk/main.py", "old/sub.py"});
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_NE(slurp(repo() / "old/sub.py").find("def fetch(self)"), std::string::npos);
    EXPECT_TRUE(has(r, "renamed all the same, for what keep names there is a definition that goes "
                       "with this one:\n- old/sub.py:5\n"))
        << r.text;
}

// The preview showed more edits than are written: by the caller's word, and no change of the disk.
TEST_F(EngineMcpKeep, WhatIsKeptIsNoChangeSinceThePreview) {
    const auto preview = save("");
    EXPECT_TRUE(has(preview, "+++ b/old/legacy.py\n")) << preview.text;
    const auto r = save(R"(,"apply":true,"keep":["old/"])");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "old/legacy.py"), kUser);
}

TEST_F(EngineMcpKeep, ADeleteRefusesSuchAnEntryToo) {
    const auto r = call("edit_symbol", R"({"handle":"desk/b.py:save","op":"delete","apply":true,)" +
                                           list({"old/", "desk/user.py", "desk/usr.py"}) + "}");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_TRUE(has(r, "no use of it there (1):\n- \"desk/usr.py\"\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "desk/b.py"), "def save():\n    return 1\n");
}

TEST_F(EngineMcpKeep, AMoveLeavesTheImportsThere) {
    const std::string move = R"({"handle":"desk/b.py","new_name":"till/b.py","apply":true,)";
    const auto wrong = call("rename", move + list({"old/legacy.py:2"}) + "}");
    EXPECT_TRUE(wrong.text.starts_with("status: refused\n")) << wrong.text;
    EXPECT_TRUE(has(wrong, "no use of it there (1):\n- \"old/legacy.py:2\"\n")) << wrong.text;
    EXPECT_TRUE(std::filesystem::exists(repo() / "desk/b.py"));
    const auto r = call("rename", move + list({"old/"}) + "}");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_TRUE(has(r, "kept as they are: 1\n")) << r.text;
    EXPECT_EQ(slurp(repo() / "old/legacy.py"), kUser);
    EXPECT_EQ(slurp(repo() / "desk/user.py"), "from till.b import save\n\nsave()\n");
}

class EngineMcpKeptKey : public ulsp::test::McpFixture {};

// The key that a file hands it out by has no edge, and is a question at first. That who imports it
// is written by the new name proves it: then it is a use that still says the old one, and is told
// so.
TEST_F(EngineMcpKeptKey, IsToldAsTheProvenUseThatItIs) {
    spit(repo() / "a.js", "function open() { return 1; }\nexports.open =\n  open;\n");
    spit(repo() / "b.js", "const m = require('./a');\nm.open();\n");
    start();
    const auto r = call("rename", R"({"handle":"a.js:open","new_name":"start","apply":true,)"
                                  R"("keep":["a.js:2"]})");
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    EXPECT_TRUE(has(r, "kept as they are: 1\nproven uses among them, which still say `open` (1):\n"
                       "- a.js:2  exports.open =\n"))
        << r.text;
}

} // namespace
