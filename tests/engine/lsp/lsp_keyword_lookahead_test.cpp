// Completion offers a keyword only where the grammar accepts its token after
// the last token before the cursor (the parse table's lookahead set), and the
// whole list wherever the tree cannot say. Syntax-error text takes no
// "expected" from the same table: pinned below, with what the spike found.
#include "lsp_fixture.hpp"

#include <algorithm>

namespace ulsp::test {
namespace {

class LspKeywordLookahead : public LspFixture {
protected:
    void SetUp() override { start(); }

    /// The keywords (CompletionItemKind 14) offered at the `|` of `marked`
    /// (removed before the document opens). The column counts UTF-16 units,
    /// as clients do.
    std::vector<std::string> keywords(const std::string& name, const std::string& marked,
                                      const std::string& language) {
        const auto cursor = marked.find('|');
        EXPECT_NE(cursor, std::string::npos) << "no cursor in: " << marked;
        const std::string before = marked.substr(0, cursor);
        const auto u = uri(name);
        open(u, before + marked.substr(cursor + 1), language);
        const auto line =
            static_cast<std::uint32_t>(std::count(before.begin(), before.end(), '\n'));
        std::uint32_t column = 0;
        for (const char c : before.substr(before.rfind('\n') + 1)) {
            const auto byte = static_cast<unsigned char>(c);
            column += byte >= 0xF0 ? 2 : (byte & 0xC0U) == 0x80U ? 0 : 1;
        }
        const Reply r = request("textDocument/completion", at(u, line, column));
        EXPECT_EQ(r.error(), 0) << r.message();
        std::vector<std::string> out;
        for (const auto& item : r.result().require("items").elements()) {
            if (item.require("kind").as_int() == 14) {
                out.emplace_back(item.require("label").as_string());
            }
        }
        return out;
    }

    std::vector<std::string> messages(const std::string& name, const std::string& text,
                                      const std::string& language) {
        const auto u = uri(name);
        open(u, text, language);
        std::vector<std::string> out;
        for (const auto& item :
             diagnostics(u, 1)->root().require("params").require("diagnostics").elements()) {
            out.emplace_back(item.require("message").as_string());
        }
        return out;
    }

    static bool has(const std::vector<std::string>& list, std::string_view label) {
        return std::find(list.begin(), list.end(), label) != list.end();
    }
};

TEST_F(LspKeywordLookahead, TypeScriptOffersOnlyWhatMayFollowAnInitializer) {
    const auto offered = keywords("src/k.ts", "const x = re|", "typescript");
    EXPECT_TRUE(has(offered, "readonly")); // `readonly string[]`-style type assertions
    EXPECT_FALSE(has(offered, "return"));
}

TEST_F(LspKeywordLookahead, TheCursorIsFoundAfterAnAstralCharacterOnItsLine) {
    // U+1F600 is four bytes and two UTF-16 units, and the line goes on after
    // the cursor: a column read in another unit lands off the `re`, where the
    // prefix is empty and `new` is offered too.
    const auto offered =
        keywords("src/e.ts", "const s = \"\U0001F600\"; const x = re| + 1;\n", "typescript");
    EXPECT_TRUE(has(offered, "readonly"));
    EXPECT_FALSE(has(offered, "return"));
    EXPECT_FALSE(has(offered, "new"));
}

TEST_F(LspKeywordLookahead, CppOffersOnlyWhatMayFollowReturn) {
    const auto offered = keywords("src/k.cpp", "int f() { return s|", "cpp");
    EXPECT_TRUE(has(offered, "sizeof"));
    EXPECT_FALSE(has(offered, "switch"));
    EXPECT_FALSE(has(offered, "struct"));
}

TEST_F(LspKeywordLookahead, PythonOffersOnlyWhatMayFollowIf) {
    const auto offered = keywords("pkg/k.py", "def f():\n    if no|", "python");
    EXPECT_TRUE(has(offered, "not"));
    EXPECT_FALSE(has(offered, "nonlocal"));
}

TEST_F(LspKeywordLookahead, AKeywordTheGrammarHasNoTokenForIsAlwaysOffered) {
    // `self` is the plugin's, not a token of the Python grammar: no lookahead
    // set can speak for it.
    EXPECT_TRUE(has(keywords("pkg/s.py", "def f():\n    if se|", "python"), "self"));
}

TEST_F(LspKeywordLookahead, AStatementAfterAHiddenTerminatorKeepsTheFullList) {
    // Python's newline and TypeScript's automatic semicolon are tokens the
    // tree does not show: what follows them is not in the state after `1`.
    EXPECT_TRUE(has(keywords("pkg/n.py", "x = 1\nre|", "python"), "return"));
    EXPECT_TRUE(has(keywords("src/n.ts", "const x = 1\nre|", "typescript"), "return"));
}

TEST_F(LspKeywordLookahead, ATokenThatReducedBeforeItShiftedKeepsTheFullList) {
    // `;` was read in a state that reduces first: tree-sitter gives it no next state (0).
    EXPECT_TRUE(has(keywords("src/r.cpp", "int f() { int x = 1; re|", "cpp"), "return"));
}

TEST_F(LspKeywordLookahead, ADocumentWithNoTokenBeforeTheCursorKeepsTheFullList) {
    const auto offered = keywords("src/empty.ts", "re|", "typescript");
    EXPECT_TRUE(has(offered, "return"));
    EXPECT_TRUE(has(offered, "readonly"));
}

TEST_F(LspKeywordLookahead, AnUnfinishedLineAboveTheCursorKeepsTheFullList) {
    // The state after `1` admits operators and `;` only, and recovery (an
    // ERROR around the `1`, or a MISSING `;`) does not change it: a new line
    // in a text that does not parse is not filtered by the line above.
    EXPECT_TRUE(has(keywords("src/e.cpp", "int f() { int x = 1\nre|; }", "cpp"), "return"));
    EXPECT_TRUE(has(keywords("src/m.cpp", "int f() {\n  int x = 1\n  re|\n}\n", "cpp"), "return"));
    EXPECT_TRUE(has(keywords("src/e.ts", "function f() { g(1\nre| }", "typescript"), "return"));
}

TEST_F(LspKeywordLookahead, ALaterLineOfATextThatParsesIsStillFiltered) {
    const auto offered = keywords("src/l.ts", "const x =\n  re|;\n", "typescript");
    EXPECT_TRUE(has(offered, "readonly"));
    EXPECT_FALSE(has(offered, "return"));
}

TEST_F(LspKeywordLookahead, RecoveryInAnotherStatementDoesNotLiftTheFilter) {
    const auto offered =
        keywords("src/o.ts", "const x =\n  re|;\nfunction f() { return (1 + 2; }\n", "typescript");
    EXPECT_TRUE(has(offered, "readonly"));
    EXPECT_FALSE(has(offered, "return"));
}

// The spike (Python, TypeScript, C++): the lookahead set of the last token
// before an ERROR node did not contain the token that fixes the file in any
// of eleven broken fixtures. Recovery either swallows the statement from its
// first token (no token before the error), or wraps a token that WAS valid
// (`=` below) — "expected `=`" on an `=` is worse than no expectation. So
// ERROR text names what is unexpected, and nothing else.
TEST_F(LspKeywordLookahead, ErrorDiagnosticsNameNoExpectedToken) {
    using Messages = std::vector<std::string>;
    EXPECT_EQ(messages("pkg/colon.py", "def f()\n    pass\n", "python"),
              Messages{"syntax error: unexpected `def f()`"});
    EXPECT_EQ(messages("src/init.ts", "const x = ;\n", "typescript"),
              Messages{"syntax error: unexpected `=`"});
    EXPECT_EQ(messages("src/paren.cpp", "int f( { return 1; }\n", "cpp"),
              Messages{"syntax error: unexpected `int f( { return 1; }`"});
}

TEST_F(LspKeywordLookahead, MissingTokenDiagnosticsAreUnchanged) {
    using Messages = std::vector<std::string>;
    EXPECT_EQ(messages("src/missing.ts", "function f() { return (1 + 2; }\n", "typescript"),
              Messages{"syntax error: missing `)`"});
}

} // namespace
} // namespace ulsp::test
