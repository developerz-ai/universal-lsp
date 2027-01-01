// An editor has no `keep`: what cannot be read, and may use the name, stops its rename. Moving a
// file it does by itself, so there it is said.
#include "lsp_navigation_fixture.hpp"

#include <string>
#include <string_view>

#if !defined(_WIN32)
#include <unistd.h>

namespace ulsp::test {
namespace {

class LspUnreadable : public LspNavigation {
protected:
    void SetUp() override {
        if (::geteuid() == 0) {
            GTEST_SKIP() << "root reads every directory";
        }
        spit(repo() / "till/open.ts", "export function openTill() {\n  const sum = 1;\n"
                                      "  return sum;\n}\n");
        spit(repo() / "shut/there.ts", "import { openTill } from '../till/open';\n\nopenTill();\n");
        fs::permissions(repo() / "shut", fs::perms::none);
        LspNavigation::SetUp();
    }

    void TearDown() override {
        std::error_code none;
        fs::permissions(repo() / "shut", fs::perms::owner_all, none);
    }

    Reply rename(std::uint32_t line, std::uint32_t character) {
        open(uri("till/open.ts"), slurp(repo() / "till/open.ts"), "typescript");
        return rename_again(line, character);
    }

    /// Of the document that is open.
    Reply rename_again(std::uint32_t line, std::uint32_t character) {
        return request("textDocument/rename", R"({"textDocument":{"uri":")" + uri("till/open.ts") +
                                                  R"("},"position":)" + position(line, character) +
                                                  R"(,"newName":"total"})");
    }
};

TEST_F(LspUnreadable, ARenameIsRefusedWithThePath) {
    const auto refused = rename(0, 18);
    EXPECT_NE(refused.error(), 0);
    EXPECT_NE(std::string(refused.message()).find("cannot be read, and may use the name (shut/: "),
              std::string::npos)
        << refused.message();
}

// No event says that it can be read, and an editor asks for no `settle`: the rename itself looks.
TEST_F(LspUnreadable, OnceItCanBeReadItIsRenamedToo) {
    EXPECT_NE(rename(0, 18).error(), 0);
    fs::permissions(repo() / "shut", fs::perms::owner_all);
    const auto r = rename_again(0, 18);
    ASSERT_EQ(r.error(), 0) << r.message();
    EXPECT_TRUE(r.result().require("changes").field(uri("shut/there.ts")).present());
}

TEST_F(LspUnreadable, OneOfALocalIsNot) {
    const auto r = rename(1, 9);
    EXPECT_EQ(r.error(), 0) << r.message();
}

TEST_F(LspUnreadable, AMovedFileSaysWhatMayImportIt) {
    const auto r = request("workspace/willRenameFiles",
                           R"({"files":[{"oldUri":")" + uri("till/open.ts") + R"(","newUri":")" +
                               uri("till/opened.ts") + R"("}]})");
    ASSERT_EQ(r.error(), 0) << r.message();
    const auto said = log_.wait(
        [](const rpc::JsonValue& m) {
            const auto method = m.field("method");
            return method.present() && method.as_string() == "window/showMessage" &&
                   m.require("params").require("message").as_string().find("cannot be read") !=
                       std::string_view::npos;
        },
        "a message");
    EXPECT_NE(said.find("1 path cannot be read, and may import what moves: shut/ ("),
              std::string::npos)
        << said;
}

} // namespace
} // namespace ulsp::test
#endif
