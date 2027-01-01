#include "../lsp/lsp_navigation_fixture.hpp"

#include <iostream>

namespace ulsp::test {
namespace {

class MutationLsp : public LspFixture {
protected:
    Reply rename(const std::string& path, int line, int column, const std::string& name) {
        const auto position = std::to_string(line) + R"(,"character":)" + std::to_string(column);
        const auto doc = R"({"textDocument":{"uri":")" + uri(path) + R"("},"position":{"line":)";
        const auto params = doc + position + R"(},"newName":")" + name + "\"}";
        const auto before = slurp(repo() / path);
        auto reply = request("textDocument/rename", params);
        std::cout << "textDocument/rename " << params << '\n';
        std::cout << dump(reply) << '\n';
        std::cout << "before:\n" << before << "after:\n" << slurp(repo() / path);
        return reply;
    }
};

TEST_F(MutationLsp, RefusesSavedRuntimeHook) {
    const std::string content = "extends Node\nfunc _ready():\n\tpass\n";
    spit(repo() / "panel.gd", content);
    start();
    settle_index();
    open(uri("panel.gd"), content, "gdscript");
    const auto reply = rename("panel.gd", 1, 6, "setup");
    EXPECT_NE(reply.error(), 0);
    EXPECT_FALSE(reply.result().present());
    EXPECT_NE(reply.message().find("runtime hook"), std::string::npos) << reply.message();
    EXPECT_EQ(slurp(repo() / "panel.gd"), content);
}

TEST_F(MutationLsp, ChecksDestinationInOpenClass) {
    const std::string content = "export class Panel {\n    setup() {}\n}\n";
    spit(repo() / "panel.ts", content);
    start();
    settle_index();
    open(uri("panel.ts"), "// draft\n" + content, "typescript");
    const auto reply = rename("panel.ts", 2, 5, "constructor");
    EXPECT_FALSE(reply.result().present());
    EXPECT_NE(reply.message().find("constructor"), std::string::npos) << reply.message();
    EXPECT_EQ(slurp(repo() / "panel.ts"), content);
}

TEST_F(MutationLsp, OrdinaryMethodReturnsExactEdit) {
    const std::string content = "export class Panel {\n    setup() {}\n}\n";
    spit(repo() / "panel.ts", content);
    start();
    settle_index();
    open(uri("panel.ts"), content, "typescript");
    const auto reply = rename("panel.ts", 1, 5, "configure");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    const auto edits = reply.result().require("changes").require(uri("panel.ts")).elements();
    ASSERT_EQ(edits.size(), 1U);
    const auto range = edits[0].require("range");
    EXPECT_EQ(range.require("start").require("line").as_int(), 1);
    EXPECT_EQ(range.require("start").require("character").as_int(), 4);
    EXPECT_EQ(range.require("end").require("line").as_int(), 1);
    EXPECT_EQ(range.require("end").require("character").as_int(), 9);
    EXPECT_EQ(edits[0].require("newText").as_string(), "configure");
    EXPECT_EQ(slurp(repo() / "panel.ts"), content);
}

TEST_F(MutationLsp, RefusesPythonEntryPoint) {
    const std::string content = "def load():\n    return 1\n";
    const std::string manifest = "[project.scripts]\nx = \"mutation_entry:load\"\n";
    spit(repo() / "mutation_entry.py", content);
    spit(repo() / "pyproject.toml", manifest);
    start();
    settle_index();
    open(uri("mutation_entry.py"), content, "python");
    const auto reply = rename("mutation_entry.py", 0, 5, "fetch");
    EXPECT_NE(reply.error(), 0);
    EXPECT_FALSE(reply.result().present());
    EXPECT_NE(reply.message().find("pyproject.toml:2"), std::string::npos) << reply.message();
    EXPECT_EQ(slurp(repo() / "mutation_entry.py"), content);
    EXPECT_EQ(slurp(repo() / "pyproject.toml"), manifest);
}

TEST_F(MutationLsp, WriteTargetLiveBinding) {
    const std::string saved = "export function value() {}\n";
    spit(repo() / "a.ts", saved);
    start();
    settle_index();
    open(uri("a.ts"), "// draft\n" + saved, "typescript");
    const auto bad = rename("a.ts", 1, 17, "await");
    EXPECT_FALSE(bad.result().present());
    EXPECT_NE(bad.message().find("a.ts:2"), std::string::npos) << bad.message();
    const auto good = rename("a.ts", 1, 17, "async");
    ASSERT_EQ(good.error(), 0) << good.message();
    const auto edits = good.result().require("changes").require(uri("a.ts")).elements();
    ASSERT_EQ(edits.size(), 1U);
    EXPECT_EQ(edits[0].require("newText").as_string(), "async");
    const auto range = edits[0].require("range");
    EXPECT_EQ(range.require("start").require("line").as_int(), 1);
    EXPECT_EQ(range.require("start").require("character").as_int(), 16);
    EXPECT_EQ(range.require("end").require("character").as_int(), 21);
    EXPECT_EQ(slurp(repo() / "a.ts"), saved);
}

TEST_F(MutationLsp, WriteTargetLiveJavaFilename) {
    const std::string saved = "class Till {}\n";
    spit(repo() / "Till.java", saved);
    start();
    settle_index();
    open(uri("Till.java"), "public " + saved, "java");
    const auto bad = rename("Till.java", 0, 14, "Counter");
    EXPECT_FALSE(bad.result().present());
    EXPECT_NE(bad.message().find("Till.java"), std::string::npos) << bad.message();
    EXPECT_NE(bad.message().find("Counter.java"), std::string::npos) << bad.message();
    EXPECT_EQ(slurp(repo() / "Till.java"), saved);
    EXPECT_FALSE(fs::exists(repo() / "Counter.java"));
}

TEST_F(MutationLsp, WriteTargetLocalRustEdition) {
    const std::string saved = "pub fn demo() { let total = 1; println!(\"{total}\"); }\n";
    spit(repo() / "Cargo.toml",
         "[package]\nname = \"demo\"\nversion = \"0.1.0\"\nedition = \"2021\"\n");
    spit(repo() / "src/lib.rs", saved);
    start();
    settle_index();
    open(uri("src/lib.rs"), "// draft\n" + saved, "rust");
    const auto bad = rename("src/lib.rs", 1, 21, "await");
    EXPECT_NE(bad.error(), 0);
    EXPECT_FALSE(bad.result().present());
    const auto good = rename("src/lib.rs", 1, 21, "gen");
    ASSERT_EQ(good.error(), 0) << good.message();
    const auto edits = good.result().require("changes").require(uri("src/lib.rs")).elements();
    ASSERT_EQ(edits.size(), 2U);
    std::size_t offset = 0;
    for (const auto& e : edits) {
        offset = saved.find("total", offset);
        ASSERT_NE(offset, std::string::npos);
        EXPECT_EQ(e.require("newText").as_string(), "gen");
        const auto start = e.require("range").require("start");
        EXPECT_EQ(start.require("line").as_int(), 1);
        const auto column = start.require("character").as_int();
        EXPECT_EQ(column, static_cast<std::int64_t>(offset));
        EXPECT_EQ(e.require("range").require("end").require("character").as_int(), column + 5);
        offset += 5;
    }
    EXPECT_EQ(slurp(repo() / "src/lib.rs"), saved);
}

TEST_F(MutationLsp, WriteTargetLocalCsharpVerbatim) {
    const std::string saved = "class C { int M() { int @class = 1; return @class; } }\n";
    spit(repo() / "escape.cs", saved);
    start();
    settle_index();
    open(uri("escape.cs"), "// draft\n" + saved, "csharp");
    const auto reply = rename("escape.cs", 1, 26, "total");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    const auto edits = reply.result().require("changes").require(uri("escape.cs")).elements();
    ASSERT_EQ(edits.size(), 2U);
    std::size_t offset = 0;
    for (const auto& e : edits) {
        offset = saved.find("@class", offset);
        ASSERT_NE(offset, std::string::npos);
        const auto range = e.require("range");
        EXPECT_EQ(range.require("start").require("line").as_int(), 1);
        EXPECT_EQ(range.require("start").require("character").as_int(),
                  static_cast<std::int64_t>(offset));
        offset += 6;
        EXPECT_EQ(range.require("end").require("character").as_int(),
                  static_cast<std::int64_t>(offset));
        EXPECT_EQ(e.require("newText").as_string(), "total");
    }
    EXPECT_EQ(slurp(repo() / "escape.cs"), saved);
}

TEST_F(MutationLsp, CsharpAnonymousObjectLocalRename) {
    const std::string saved = "class C { object M() { int total = 1; "
                              "return new { a = new { total }, b = new { Total = total } }; } }\n";
    spit(repo() / "local.cs", saved);
    start();
    settle_index();
    open(uri("local.cs"), saved, "csharp");
    const auto reply = rename("local.cs", 0, 27, "count");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    auto changed = saved;
    const auto edits = reply.result().require("changes").require(uri("local.cs")).elements();
    ASSERT_EQ(edits.size(), 3U);
    for (auto it = edits.rbegin(); it != edits.rend(); ++it) {
        const auto range = it->require("range");
        const auto begin = range.require("start").require("character").as_int();
        const auto end = range.require("end").require("character").as_int();
        changed.replace(static_cast<std::size_t>(begin), static_cast<std::size_t>(end - begin),
                        it->require("newText").as_string());
    }
    EXPECT_EQ(changed,
              "class C { object M() { int count = 1; "
              "return new { a = new { total = count }, b = new { Total = count } }; } }\n");
    EXPECT_EQ(slurp(repo() / "local.cs"), saved);
}

} // namespace
} // namespace ulsp::test
