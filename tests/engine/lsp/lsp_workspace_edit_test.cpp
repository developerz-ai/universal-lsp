// What the edits of an answer are of: the texts that were open when it was begun, and files that
// are on the disk as they were indexed.
#include "lsp/workspace_edit.hpp"
#include "lsp_unsaved_fixture.hpp"

#include <string>

namespace ulsp::test {
namespace {

using lsp::detail::Documents;
using lsp::detail::OpenTexts;

constexpr std::string_view kDocument = "file:///w/a.ts";

// An editor that opens a document again may begin to count its versions anew: it has the text and
// the version then that it had, and what was read in between is of another text.
TEST(LspOpenTexts, ATextThatCameAndWentIsSeen) {
    Documents documents(
        [](const auto&) {
            return lsp::detail::Languages(lsp::detail::Languages{},
                                          &analysis::parse::LanguageRegistry::builtin());
        },
        {});
    const auto shows = [&](const std::string& text) {
        documents.close(kDocument);
        documents.open(kDocument, "typescript", 1, text);
    };
    documents.open(kDocument, "typescript", 1, "let a = 1;\n");
    const OpenTexts texts(documents);
    EXPECT_NO_THROW(texts.check());
    shows("// a line\nlet a = 1;\n");
    EXPECT_THROW(texts.check(), rpc::RpcError);
    shows("let a = 1;\n");
    EXPECT_THROW(texts.check(), rpc::RpcError);
    EXPECT_NO_THROW(OpenTexts(documents).check());
}

/// `bay/use.ts` is opened by nobody, and the index looks at the disk when it is told to.
class LspWrittenMeanwhile : public LspBuffers {
protected:
    void SetUp() override {
        write("  a.stow();\n  b.stow();\n");
        show({{"bay/one.ts", "export class One {\n  stow() { return 1; }\n}\n"},
              {"bay/two.ts", "export class Two {\n  stow() { return 2; }\n}\n"}});
    }

    void write(const std::string& calls) {
        spit(repo() / "bay/use.ts", "import { One } from './one';\nimport { Two } from './two';\n"
                                    "export function go(a: One, b: Two) {\n" +
                                        calls + "}\n");
    }

    Reply rename() {
        const auto& [path, line, character] = spot("bay/one.ts", "stow");
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + uri(path) +
                                                  R"("},"position":)" + position(line, character) +
                                                  R"(,"newName":"fresh"})");
    }
};

// The other method stands by now where the index has the use of this one.
TEST_F(LspWrittenMeanwhile, AFileThatIsNotWhatWasIndexedIsAskedAboutAgain) {
    for (const std::string calls : {"  b.stow();\n  a.stow();\n", "  b.stow();\n"}) {
        write(calls);
        const Reply reply = rename();
        EXPECT_EQ(reply.error(), static_cast<std::int64_t>(rpc::ErrorCode::content_modified))
            << calls << dump(reply);
    }
    write("  b.stow();\n  a.stow();\n");
    settle_index();
    const Reply again = rename();
    ASSERT_EQ(again.error(), 0) << again.message();
    EXPECT_EQ(edited_places(again), (Places{{"bay/one.ts", 1, 2}, {"bay/use.ts", 4, 4}}));
}

// Written, and with the text that it had.
TEST_F(LspWrittenMeanwhile, AFileThatWasSavedAsItIsStopsNothing) {
    write("  a.stow();\n  b.stow();\n");
    const Reply reply = rename();
    ASSERT_EQ(reply.error(), 0) << reply.message();
    EXPECT_EQ(edited_places(reply), (Places{{"bay/one.ts", 1, 2}, {"bay/use.ts", 3, 4}}));
}

} // namespace
} // namespace ulsp::test
