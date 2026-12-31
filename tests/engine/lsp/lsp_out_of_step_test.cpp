// A change that could not be applied: what the server has of the document is not what the editor
// shows from then on, and it says so, once, and nothing of the document until all of it comes.
#include "lsp_unsaved_fixture.hpp"

#include <optional>
#include <string>

namespace ulsp::test {
namespace {

class LspOutOfStep : public LspBuffers {
protected:
    void SetUp() override {
        show({{"bay/base.ts", "export function go() { return 1; }\n"},
              {"bay/use.ts", "import { go } from './base';\ngo();\n"},
              {"bay/apart.ts", "export function apart() { const own = 1; return own; }\n"}});
    }

    /// No version: the change is refused. What it says of that comes in no order with the answers
    /// of other lanes; a rename or a definition, asked behind a change of any document, waits for
    /// it (engine/src/lsp/method_reads.hpp, lsp_order_test.cpp).
    void lose(const std::string& path) {
        notify("textDocument/didChange",
               R"({"textDocument":{"uri":")" + uri(path) +
                   R"(","version":null},"contentChanges":[{"range":{"start":)" + position(0, 0) +
                   R"(,"end":)" + position(0, 0) + R"(},"text":"// a line\n"}]})");
        (void)request("textDocument/documentSymbol", at(uri("bay/apart.ts"), 0, 0));
        (void)request("textDocument/documentSymbol", at(uri(path), 0, 0)); // on its lane
    }

    std::size_t messages() {
        return log_.count([](const rpc::JsonValue& m) {
            const auto method = m.field("method");
            return method.present() && method.as_string() == "window/showMessage";
        });
    }

    std::int64_t asked(const std::string& method, const std::string& path, std::uint32_t line,
                       std::uint32_t character) {
        const auto place = at(uri(path), line, character);
        return request("textDocument/" + method,
                       place.substr(0, place.size() - 1) +
                           R"(,"newName":"fresh","context":{"includeDeclaration":true}})")
            .error();
    }

    static constexpr auto modified = static_cast<std::int64_t>(rpc::ErrorCode::content_modified);
};

TEST_F(LspOutOfStep, NothingIsSaidOfItAndTheUserIsToldOnce) {
    lose("bay/use.ts");
    EXPECT_EQ(messages(), 1U);
    lose("bay/use.ts");
    EXPECT_EQ(messages(), 1U);
    EXPECT_EQ(asked("definition", "bay/use.ts", 1, 0), modified);
    EXPECT_EQ(asked("hover", "bay/use.ts", 1, 0), modified);
}

TEST_F(LspOutOfStep, NoRenameLeavesItOutInSilence) {
    lose("bay/use.ts");
    EXPECT_EQ(asked("rename", "bay/base.ts", 0, 16), modified);
    EXPECT_EQ(asked("references", "bay/base.ts", 0, 16), modified);
    EXPECT_EQ(asked("rename", "bay/apart.ts", 0, 32), 0) << "of a local of another document";
}

TEST_F(LspOutOfStep, ItsWholeTextIsItAgain) {
    lose("bay/use.ts");
    edit("bay/use.ts", "go();", "go(); go();");
    EXPECT_EQ(renamed(spot("bay/base.ts", "go")), std::optional(all_of("go")));
    lose("bay/use.ts");
    EXPECT_EQ(messages(), 2U);
    open(uri("bay/use.ts"), files_.at("bay/use.ts"));
    EXPECT_EQ(renamed(spot("bay/base.ts", "go")), std::optional(all_of("go")));
}

TEST_F(LspOutOfStep, AClosedOneIsTheFileOnTheDisk) {
    lose("bay/use.ts");
    notify("textDocument/didClose", R"({"textDocument":{"uri":")" + uri("bay/use.ts") + R"("}})");
    EXPECT_EQ(renamed(spot("bay/base.ts", "go")), std::optional(all_of("go")));
}

TEST_F(LspOutOfStep, OneThatCouldNotBeOpenedIsOutOfStepToo) {
    notify("textDocument/didClose", R"({"textDocument":{"uri":")" + uri("bay/use.ts") + R"("}})");
    notify("textDocument/didOpen", R"({"textDocument":{"uri":")" + uri("bay/use.ts") +
                                       R"(","languageId":"typescript","version":null,"text":""}})");
    EXPECT_EQ(asked("definition", "bay/use.ts", 1, 0), modified);
    EXPECT_EQ(asked("rename", "bay/base.ts", 0, 16), modified);
}

// The change that brings its text says no language, and no path does.
TEST_F(LspOutOfStep, OneThatCouldNotBeOpenedHasItsLanguageOnceItsTextComes) {
    const std::string untitled = "untitled:Berth-1";
    notify("textDocument/didOpen", R"({"textDocument":{"uri":")" + untitled +
                                       R"(","languageId":"python","version":null,"text":""}})");
    notify("textDocument/didChange", R"({"textDocument":{"uri":")" + untitled +
                                         R"(","version":2},"contentChanges":[{"text":)" +
                                         json_string("def berth():\n    return 1\n") + "}]}");
    const Reply r =
        request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + untitled + R"("}})");
    ASSERT_EQ(r.error(), 0) << r.message();
    ASSERT_FALSE(r.result().is_null()) << dump(r);
    EXPECT_EQ(r.result().elements().size(), 1U) << dump(r);
}

class LspRoutes : public LspBuffers {
protected:
    void SetUp() override {
        show({{"bay/app.ts", "import { Hono } from \"hono\"\nconst app = new Hono()\n"
                             "const handler = (c: any) => c.text(\"x\")\n"
                             "app.get(\"/berth\", handler)\n"}});
    }
};

// Its rename is refused whatever the new name: it is not offered.
TEST_F(LspRoutes, TheRenameOfARouteIsNotOffered) {
    const auto [path, line, character] = spot("bay/app.ts", "/berth");
    const Reply r = request("textDocument/prepareRename", at(uri(path), line, character + 2));
    EXPECT_NE(r.error(), 0) << dump(r);
}

} // namespace
} // namespace ulsp::test
