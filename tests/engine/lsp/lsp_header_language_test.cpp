// The editor and the index give a `.h` the same language: from its whole text,
// as it stands after each edit, under the same `ulsp.toml` override.
#include "lsp_fixture.hpp"

namespace ulsp::test {
namespace {

class LspHeaderLanguage : public LspFixture {
protected:
    std::string header() const { return uri("native/shape.h"); }

    /// Symbol names and kinds, nested ones in parentheses.
    std::string symbols(const std::string& u) {
        const auto reply =
            request("textDocument/documentSymbol", R"({"textDocument":{"uri":")" + u + R"("}})");
        return reply.result().is_null() ? "<plain text>" : names(reply.result());
    }

    static std::string names(const rpc::JsonValue& list) {
        std::string out;
        for (const auto& symbol : list.elements()) {
            out += std::string(symbol.require("name").as_string()) + " ";
            if (const auto children = symbol.field("children"); children.present()) {
                out += "( " + names(children) + ") ";
            }
        }
        return out;
    }

    void insert(std::uint32_t line, const std::string& text, std::int64_t version,
                std::uint32_t end_line) {
        notify("textDocument/didChange",
               R"({"textDocument":{"uri":")" + header() + R"(","version":)" +
                   std::to_string(version) + R"(},"contentChanges":[{"range":{"start":)" +
                   position(line, 0) + R"(,"end":)" + position(end_line, 0) + R"(},"text":)" +
                   json_string(text) + "}]}");
    }
};

const std::string c_text = "int sides(int n);\n";
const std::string cpp_text = "class Box {\n  int area() const;\n};\n";

TEST_F(LspHeaderLanguage, FollowsEachEdit) {
    start();
    open(header(), c_text, "c");
    EXPECT_EQ(symbols(header()), "sides ");
    insert(1, cpp_text, 2, 1);
    EXPECT_EQ(symbols(header()), "sides Box ( area ) ");
    insert(1, "", 3, 4);
    EXPECT_EQ(symbols(header()), "sides ");
}

TEST_F(LspHeaderLanguage, ReadsPastALongLicence) {
    start();
    std::string licence = "/*\n";
    while (licence.size() < 20'000) {
        licence += " * Permission is hereby granted.\n";
    }
    open(header(), licence + " */\n" + cpp_text, "c");
    EXPECT_EQ(symbols(header()), "Box ( area ) ");
}

TEST_F(LspHeaderLanguage, AnUnopenedFileAnswersAsItWouldOpen) {
    spit(repo() / "native/shape.h", cpp_text);
    start();
    EXPECT_EQ(symbols(header()), "Box ( area ) ");
}

TEST_F(LspHeaderLanguage, TheWorkspaceOverrideWins) {
    spit(repo() / "ulsp.toml", "[languages]\n\"native/*.h\" = \"python\"\n");
    start();
    open(header(), "class Box:\n    pass\n// namespace a {\n", "c");
    EXPECT_EQ(symbols(header()), "Box ");
}

TEST_F(LspHeaderLanguage, AnOverrideWrittenMeanwhileHoldsForTheNextDocument) {
    start();
    settle_index();
    spit(repo() / "ulsp.toml", "[languages]\n\"native/*.h\" = \"python\"\n");
    open(header(), "class Box:\n    pass\n// namespace a {\n", "c");
    EXPECT_EQ(symbols(header()), "Box ");
}

TEST_F(LspHeaderLanguage, ABrokenConfigIsNotSettledAndSaysWhy) {
    start();
    settle_index();
    spit(repo() / "ulsp.toml", "[languages]\n\"native/*.h\" = \"C++!\"\n");
    const Reply settled = request("ulsp/settle", R"({"timeoutMs":60000})");
    EXPECT_FALSE(settled.result().require("settled").as_bool());
    const auto folder = settled.result().require("folders").elements().at(0);
    EXPECT_FALSE(folder.require("finished").as_bool());
    EXPECT_NE(folder.require("problem").as_string().find("C++!"), std::string_view::npos);
    const Reply status = request("ulsp/status", "{}");
    const auto shown = status.result().require("folders").elements().at(0);
    EXPECT_EQ(shown.require("state").as_string(), "ready");
    EXPECT_NE(shown.require("problem").as_string().find("C++!"), std::string_view::npos);
    open(header(), c_text, "c");
    EXPECT_EQ(symbols(header()), "sides ") << "as before it";
}

TEST_F(LspHeaderLanguage, AnOverrideToNoLanguageIsPlainText) {
    spit(repo() / "ulsp.toml", "[languages]\n\"native/*.h\" = \"nosuch\"\n");
    start();
    open(header(), cpp_text, "cpp");
    EXPECT_EQ(symbols(header()), "<plain text>");
}

} // namespace
} // namespace ulsp::test
