// `explore` asked about a file that the index has not: it answered `status: ok` with other
// definitions. That the file is not there, or what leaves it out, is the answer.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using ulsp::test::spit;
using ulsp::test::ToolCall;

bool has(const ToolCall& r, std::string_view text) {
    return r.text.find(text) != std::string::npos;
}

class EngineMcpAbsentFile : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        std::filesystem::create_directories(repo() / ".git");
        spit(repo() / ".git/HEAD", "ref: refs/heads/main\n");
        spit(repo() / ".gitignore", "/secrets/\nlocal_settings.py\n");
        spit(repo() / "app/.gitignore", "made.py\n");
        spit(repo() / "ulsp.toml", "[index]\nexclude = [\"private/\", \"vault.py\"]\n");
        for (const char* path :
             {"secrets/key.py", "local_settings.py", "app/made.py", "private/plan.py", "vault.py",
              "node_modules/left/pad.js", "secrets/my key.py"}) {
            spit(repo() / path, "KEY = 'SECRETVALUE'\n\n\ndef leak():\n    return KEY\n");
        }
        spit(repo() / "app/till.py", "def open_till():\n    return 1\n");
        spit(repo() / ".gitattributes", "*.gen.py linguist-generated\n");
        spit(repo() / "app/till.gen.py", "KEY = 'SECRETVALUE'\n");
        spit(repo() / "app/blob.py", std::string("KEY = 'SECRETVALUE'\0\n", 21));
        spit(repo() / "notes.txt", "SECRETVALUE\n");
        std::error_code refused; // by a Windows without its developer mode
        std::filesystem::create_symlink("till.py", repo() / "app/link.py", refused);
        linked_ = !refused;
        start();
    }

    ToolCall explore(const std::string& query) {
        return call("explore", R"({"query":")" + query + "\"}");
    }

    bool linked_ = false;
};

TEST_F(EngineMcpAbsentFile, WhatIsNotThereOrLeftOutIsSaidWithTheRule) {
    struct Case {
        std::string asked;
        std::string why;
    };

    for (const Case& c : {Case{"app/nope.py", "there is no such file"},
                          {"nope.py", "no indexed file is called so"},
                          {"gone/till/nope.py", "there is no such file"},
                          {"secrets/key.py", "git ignores `secrets/` (.gitignore)"},
                          {"local_settings.py", "git ignores it (.gitignore)"},
                          {"app/made.py", "git ignores it (app/.gitignore)"},
                          {"private/plan.py", "ulsp.toml excludes `private/`"},
                          {"vault.py", "ulsp.toml excludes it"},
                          {"node_modules/left/pad.js", "`node_modules/` is left out by its name"},
                          {"app/till.gen.py", ".gitattributes leaves it out by `*.gen.py`"},
                          {"app/blob.py", "it is binary"},
                          {"notes.txt", "no language plugin reads it"},
                          {"app/link.py", "it is a symbolic link"},
                          {"../else/till.py", "it is outside of the workspace"}}) {
        SCOPED_TRACE(c.asked);
        if (c.asked == "app/link.py" && !linked_) {
#if !defined(_WIN32)
            ADD_FAILURE() << "no link was made";
#endif
            continue;
        }
        const auto r = explore(c.asked);
        EXPECT_TRUE(has(r, "status: not_found\n")) << r.text;
        const auto summary = r.text.find("\nsummary: `" + c.asked + "` is not indexed: ");
        ASSERT_NE(summary, std::string::npos) << r.text;
        EXPECT_NE(r.text.substr(summary, r.text.find('\n', summary + 1) - summary).find(c.why),
                  std::string::npos)
            << r.text;
        EXPECT_FALSE(has(r, "Source Code")) << "of others\n" << r.text;
        EXPECT_FALSE(has(r, "SECRETVALUE")) << r.text;
    }
}

// In quotes a path is one however many words it has, and none of them is looked for.
TEST_F(EngineMcpAbsentFile, APathWithASpaceIsLeftOutByItsRule) {
    for (const std::string asked : {R"(\"secrets/my key.py\")", "secrets/my key.py"}) {
        const auto r = explore(asked);
        EXPECT_TRUE(has(r, "status: not_found\nsummary: `secrets/my key.py` is not indexed: git "
                           "ignores `secrets/` (.gitignore)\n"))
            << r.text;
        EXPECT_FALSE(has(r, "SECRETVALUE")) << r.text;
    }
}

// Another file that ends in the same path is not the one that is there, and the words of one that
// is not there are looked for no more than those of one without a space.
TEST_F(EngineMcpAbsentFile, APathWithASpaceIsOfNoOtherFile) {
    write_file("web/secrets/my key.py", "def shown():\n    return 1\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto there = explore(R"(\"secrets/my key.py\")");
    EXPECT_TRUE(has(there, "status: not_found\nsummary: `secrets/my key.py` is not indexed: git "
                           "ignores `secrets/` (.gitignore)\n"))
        << there.text;
    EXPECT_TRUE(has(explore(R"(\"web/secrets/my key.py\")"), "\n1\tdef shown():\n"));
    const auto gone = explore(R"(\"app/missing till.py\")");
    EXPECT_TRUE(has(gone, "status: not_found\nsummary: `app/missing till.py` is not indexed: "
                          "there is no such file\n"))
        << gone.text;
    const auto asked = explore(R"(how does \"app/missing till.py\" open_till)");
    EXPECT_TRUE(has(asked, "`app/missing till.py` is not indexed: there is no such file.\n"))
        << asked.text;
    // A bracket parts it no more. `/page.py` was "outside of the workspace".
    const auto grouped = explore(R"(\"app/(shop)/page.py\")");
    EXPECT_TRUE(has(grouped, "status: not_found\nsummary: `app/(shop)/page.py` is not indexed: "
                             "there is no such file\n"))
        << grouped.text;
    // Counter-examples: a message that ends in a path, and two files.
    for (const std::string text :
         {R"(\"cannot read app/till.py\")", R"(\"app/till.py app/till.py\")"}) {
        const auto r = explore(text);
        EXPECT_TRUE(has(r, "\n1\tdef open_till():\n")) << r.text;
        EXPECT_FALSE(has(r, "not indexed")) << r.text;
    }
    for (const std::string text : {R"(\"app/till.py,app/till.py\")", R"(\"path=app/till.py\")"}) {
        EXPECT_FALSE(has(explore(text), "not indexed")) << text;
    }
}

// What else was asked for is answered, and before that it says what is missing.
TEST_F(EngineMcpAbsentFile, BesideWhatIsThereItIsSaidFirst) {
    const auto r = explore("app/nope.py open_till");
    EXPECT_TRUE(has(r, "status: ok\n")) << r.text;
    EXPECT_TRUE(has(r, "**Exploration: app/nope.py open_till**\n\n"
                       "`app/nope.py` is not indexed: there is no such file.\n"))
        << r.text;
    EXPECT_TRUE(has(r, "\n1\tdef open_till():\n")) << r.text;
    const auto asked = explore("how does secrets/key.py leak");
    EXPECT_TRUE(has(asked, "`secrets/key.py` is not indexed: git ignores `secrets/`"))
        << asked.text;
    EXPECT_FALSE(has(asked, "SECRETVALUE")) << asked.text;
}

// Another of its name is no answer to a path that leads to this one.
TEST_F(EngineMcpAbsentFile, ANamesakeElsewhereDoesNotHideIt) {
    const auto r = explore("till.gen.py");
    EXPECT_TRUE(has(r, "`till.gen.py` is not indexed: no indexed file is called so")) << r.text;
    write_file("web/secrets/key.py", "def shown():\n    return 1\n");
    ASSERT_FALSE(call("settle", R"({"timeout_ms":8000})").is_error);
    const auto both = explore("secrets/key.py");
    EXPECT_TRUE(has(both, "`secrets/key.py` is not indexed: git ignores `secrets/`")) << both.text;
}

// One that is there under another spelling is that one, and what is no file is none.
TEST_F(EngineMcpAbsentFile, AFileThatIsThereIsFoundHoweverItIsWritten) {
    for (const std::string& asked :
         {std::string("app//till.py"), std::string("./app/./till.py"),
          std::string("secrets/../app/till.py"), std::string("app\\\\till.py"),
          (std::filesystem::canonical(repo()) / "app/till.py").generic_string() + ":2"}) {
        SCOPED_TRACE(asked);
        const auto r = explore(asked);
        EXPECT_TRUE(has(r, "status: ok\n")) << r.text;
        EXPECT_TRUE(has(r, "\n1\tdef open_till():\n")) << r.text;
        EXPECT_FALSE(has(r, "not indexed")) << r.text;
        EXPECT_FALSE(has(r, "no exact match")) << r.text;
    }
    // A directory is its files: no term is left that nothing here is called.
    for (const std::string& asked :
         {std::string("app/"), std::string("./app"), std::string("app//"),
          std::string("secrets/../app"),
          (std::filesystem::canonical(repo()) / "app").generic_string()}) {
        SCOPED_TRACE(asked);
        const auto r = explore(asked);
        EXPECT_TRUE(has(r, "status: ok\n")) << r.text;
        EXPECT_TRUE(has(r, "\n1\tdef open_till():\n")) << r.text;
        EXPECT_FALSE(has(r, "no exact match")) << r.text;
    }
    EXPECT_TRUE(has(explore("app/TILL.py"), "Files called so: app/till.py\n"));
    for (const std::string asked :
         {"till/open", "Till.go", "how does node.js open a till", "GET /till/open.py"}) {
        SCOPED_TRACE(asked);
        EXPECT_FALSE(has(explore(asked), "there is no such file"));
    }
}

} // namespace
