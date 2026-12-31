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

} // namespace
} // namespace ulsp::test
