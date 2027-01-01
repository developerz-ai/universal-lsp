// A public type of Java and the file that is called after it, in an editor's rename of the type: no
// compiler takes the one without the other. The client renames the file where it says that it can,
// and else nothing is renamed. mcp_own_file_test.cpp asks the same of the tool, which writes
// itself.
#include "lsp_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::test {
namespace {

const std::string kTill = "package shop;\npublic class Till {\n  public Till() {}\n}\n";
const std::string kUse = "package shop;\nclass Use {\n  Object go() { return new Till(); }\n}\n";

/// The fixture puts these where `textDocument`'s capabilities go.
constexpr const char* kRenames =
    R"({},"workspace":{"workspaceEdit":{"documentChanges":true,"resourceOperations":["create","rename"]}})";
constexpr const char* kRenamesAlone = // Neovim 0.10
    R"({},"workspace":{"workspaceEdit":{"resourceOperations":["rename","create","delete"]}})";
constexpr const char* kCreatesAlone =
    R"({},"workspace":{"workspaceEdit":{"documentChanges":true,"resourceOperations":["create"]}})";

class LspOwnFile : public LspFixture {
protected:
    void begin(const char* capabilities) {
        spit(repo() / "shop/Till.java", kTill);
        spit(repo() / "shop/Use.java", kUse);
        start(R"(["utf-16"])", {}, capabilities);
        settle_index();
    }

    Reply rename(const std::string& path, std::uint32_t line, std::uint32_t character) {
        std::string params = at(uri(path), line, character);
        params.pop_back();
        return request("textDocument/rename", params + R"(,"newName":"Chest"})");
    }

    /// The changes in their order: `edit <uri>`, `rename <uri> <uri>`.
    static std::vector<std::string> changes(const Reply& reply) {
        std::vector<std::string> out;
        for (const auto& each : reply.result().require("documentChanges").elements()) {
            const auto kind = each.field("kind");
            if (!kind.present()) {
                out.push_back("edit " +
                              std::string(each.require("textDocument").require("uri").as_string()));
                continue;
            }
            out.push_back(std::string(kind.as_string()) + " " +
                          std::string(each.require("oldUri").as_string()) + " " +
                          std::string(each.require("newUri").as_string()));
        }
        return out;
    }

    void refused(const Reply& reply, std::string_view why) {
        EXPECT_NE(reply.error(), 0);
        EXPECT_NE(reply.message().find(why), std::string::npos) << reply.message();
        EXPECT_NE(reply.message().find("nothing was changed"), std::string::npos);
    }
};

TEST_F(LspOwnFile, GoesAlongWithAPublicClassOfJava) {
    begin(kRenames);
    open(uri("shop/Till.java"), kTill, "java");
    const std::vector<std::string> wanted{
        "edit " + uri("shop/Till.java"), "edit " + uri("shop/Use.java"),
        "rename " + uri("shop/Till.java") + " " + uri("shop/Chest.java")};
    for (const std::uint32_t line : {1U, 2U}) { // the class, its constructor
        const auto reply = rename("shop/Till.java", line, line == 1 ? 13 : 9);
        ASSERT_EQ(reply.error(), 0) << reply.message();
        EXPECT_EQ(changes(reply), wanted);
    }
    open(uri("shop/Use.java"), kUse, "java");
    const auto from_a_use = rename("shop/Use.java", 2, 27);
    ASSERT_EQ(from_a_use.error(), 0) << from_a_use.message();
    EXPECT_EQ(changes(from_a_use), wanted);
}

TEST_F(LspOwnFile, GoesAlongForAClientThatSaysNothingOfDocumentChanges) {
    begin(kRenamesAlone);
    open(uri("shop/Till.java"), kTill, "java");
    const auto reply = rename("shop/Till.java", 1, 13);
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_FALSE(reply.result().field("changes").present());
    EXPECT_EQ(changes(reply).size(), 3U);
}

// A `/` behind the `?` is of no path: the new name went behind that one, and the file kept its own.
TEST_F(LspOwnFile, HasItsNewNameInThePathOfAUriThatGoesOn) {
    begin(kRenames);
    const auto till = uri("shop/Till.java") + "?view=/source";
    open(till, kTill, "java");
    const auto reply = request("textDocument/rename",
                               R"({"textDocument":{"uri":")" + till +
                                   R"("},"position":{"line":1,"character":13},"newName":"Chest"})");
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changes(reply),
              (std::vector<std::string>{"edit " + till, "edit " + uri("shop/Use.java"),
                                        "rename " + till + " " + uri("shop/Chest.java")}));
}

// Till.java with a `class Chest` was the answer: a build that is broken.
TEST_F(LspOwnFile, StopsTheRenameWhereTheClientCannotRenameIt) {
    begin(kCreatesAlone);
    open(uri("shop/Till.java"), kTill, "java");
    refused(rename("shop/Till.java", 1, 13), "Till.java has to be Chest.java");
}

// It is what the editor shows that has to compile.
TEST_F(LspOwnFile, GoesByTheTextOfTheEditor) {
    begin(kCreatesAlone);
    const auto till = uri("shop/Till.java");
    open(till, "package shop;\nclass Till {\n  Till() {}\n}\n", "java");
    const auto reply = rename("shop/Till.java", 1, 6);
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(changes(reply).size(), 2U);
    spit(repo() / "shop/Desk.java", "package shop;\nclass Desk {}\n");
    settle_index();
    open(uri("shop/Desk.java"), "package shop;\npublic class Desk {}\n", "java");
    refused(rename("shop/Desk.java", 1, 13), "Desk.java has to be Chest.java");
}

TEST_F(LspOwnFile, IsNotPutInThePlaceOfAnotherNorRenamedBeforeItIsThere) {
    begin(kRenames);
    open(uri("shop/New.java"), "package shop;\npublic class New {}\n", "java");
    refused(rename("shop/New.java", 1, 13), "is not saved yet");
    spit(repo() / "shop/Chest.java", "package shop;\nclass Other {}\n");
    open(uri("shop/Till.java"), kTill, "java");
    refused(rename("shop/Till.java", 1, 13), "there is one of that name");
}

#if !defined(_WIN32)
// It leads to the same file, and is another entry of the directory all the same.
TEST_F(LspOwnFile, IsNotPutInThePlaceOfALinkToIt) {
    begin(kRenames);
    fs::create_symlink("Till.java", repo() / "shop/Chest.java");
    open(uri("shop/Till.java"), kTill, "java");
    refused(rename("shop/Till.java", 1, 13), "there is one of that name");
}
#endif

// Counter-examples: what is not public may stand in any file, and what stands in a class is in the
// file of that one.
TEST_F(LspOwnFile, StaysWhereNothingAsksForIt) {
    begin(kRenames);
    const std::string desk =
        "package shop;\npublic class Desk {\n  public static class Slip {}\n}\n";
    const std::string row = "package shop;\nclass Row {}\n";
    spit(repo() / "shop/Desk.java", desk);
    spit(repo() / "shop/Row.java", row);
    settle_index();
    open(uri("shop/Desk.java"), desk, "java");
    open(uri("shop/Row.java"), row, "java");
    const auto slip = rename("shop/Desk.java", 2, 22);
    ASSERT_EQ(slip.error(), 0) << slip.message();
    EXPECT_EQ(changes(slip), std::vector<std::string>{"edit " + uri("shop/Desk.java")});
    const auto its = rename("shop/Row.java", 1, 6);
    ASSERT_EQ(its.error(), 0) << its.message();
    EXPECT_EQ(changes(its), std::vector<std::string>{"edit " + uri("shop/Row.java")});
}

} // namespace
} // namespace ulsp::test
