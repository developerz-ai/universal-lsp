// Where indentation is the syntax, a text that `edit_symbol` puts in a place has to have that of
// the place. A caller writes a method as he would by itself, from the first column: put so into a
// class it was a `def` without a body, which the parser takes and Python does not.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using ulsp::test::ToolCall;

class EngineMcpIndent : public ulsp::test::McpFixture {
protected:
    void serve(const std::string& path, const std::string& text) {
        path_ = path;
        text_ = text;
        spit(repo() / path, text);
        start();
    }

    ToolCall edit(const std::string& handle, const std::string& op, const std::string& text) {
        return call("edit_symbol", R"({"handle":)" + ulsp::render::quote(path_ + ":" + handle) +
                                       R"(,"op":")" + op + R"(","text":)" +
                                       ulsp::render::quote(text) + R"(,"apply":true})");
    }

    /// Applied, and the file is `expected`; then it is as it was served.
    void becomes(const ToolCall& r, const std::string& expected) {
        EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
        EXPECT_EQ(slurp(repo() / path_), expected);
        write_file(path_, text_);
    }

    void refused(const ToolCall& r) const {
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("parse errors"), std::string::npos) << r.text;
        EXPECT_EQ(slurp(repo() / path_), text_);
    }

private:
    std::string path_;
    std::string text_;
};

const std::string kHead = "class A:\n    ";
const std::string kLoad = "def load(self):\n        return 1";
const std::string kTwo = "\n\n    def two(self):\n        return 2\n";
const std::string kTail = "\n\nprint(A().load())\n";

TEST_F(EngineMcpIndent, ABodyIsPutAsItsPlaceIs) {
    serve("app/a.py", kHead + kLoad + kTwo + kTail);

    struct Case {
        std::string text;
        std::string put;
    };

    for (const auto& [text, put] : std::vector<Case>{
             {"def load(self):\n    x = 10\n    return x",
              "def load(self):\n        x = 10\n        return x"},
             {"def load(self):\n    if self:\n        return 1\n    return 2",
              "def load(self):\n        if self:\n            return 1\n        return 2"},
             {"@property\ndef load(self):\n    return 3",
              "@property\n    def load(self):\n        return 3"},
             {"def load(self):\n    return 1\n\ndef more(self):\n    return 2",
              "def load(self):\n        return 1\n\n    def more(self):\n        return 2"},
             {"def load(self): return 1\ndef more(self): return 2",
              "def load(self): return 1\n    def more(self): return 2"},
             {"    def load(self):\n        return 5", "def load(self):\n        return 5"},
             // The lines of a text that is a value are its value; a doc's are not.
             {"def load(self):\n    \"\"\"Doc.\n\n    More.\n    \"\"\"\n    return \"\"\"a\n  "
              "b\"\"\"",
              "def load(self):\n        \"\"\"Doc.\n\n        More.\n        \"\"\"\n"
              "        return \"\"\"a\n  b\"\"\""}}) {
        becomes(edit("A.load", "replace_body", text), kHead + put + kTwo + kTail);
    }
}

// It stands by itself as a doc does, and what it runs is given the text as it is written.
TEST_F(EngineMcpIndent, AFormattedStringIsNoDoc) {
    serve("app/a.py", kHead + kLoad + kTwo + kTail);
    for (const std::string text : {"f\"\"\"{print('''a\nb''')}\"\"\"", "'' f'''\n{print()}\n'''"}) {
        becomes(edit("A.load", "replace_body", "def load(self):\n    " + text),
                kHead + "def load(self):\n        " + text + kTwo + kTail);
    }
}

TEST_F(EngineMcpIndent, WhatStandsRightIsPutAsItIsGiven) {
    serve("app/a.py", kHead + kLoad + kTwo + kTail);
    for (const std::string text : {"def load(self):\n        return 6", "def load(self): return 8",
                                   "def load(self):\n            return 9"}) {
        becomes(edit("A.load", "replace_body", text), kHead + text + kTwo + kTail);
    }
}

// It became a function of the module, the last method of a class, and of the method before it.
TEST_F(EngineMcpIndent, AnInsertionStandsBesideTheDefinition) {
    serve("app/a.py", kHead + kLoad + kTwo + kTail);
    const std::string put = "\n    def three(self):\n        return 3\n";
    for (const std::string text :
         {"\ndef three(self):\n    return 3", "\n    def three(self):\n        return 3"}) {
        becomes(edit("A.two", "insert_after", text), kHead + kLoad + kTwo + put + kTail);
        becomes(edit("A.load", "insert_after", text),
                kHead + kLoad + "\n" + put + kTwo.substr(1) + kTail);
    }
    becomes(edit("A.load", "insert_before", "def zero(self):\n    return 0\n\n"),
            kHead + "def zero(self):\n        return 0\n\n    " + kLoad + kTwo + kTail);
}

// What defines nothing was put as it is given: after the last method into the module, where
// `__module__` is no name, and after a function of the module into its body.
TEST_F(EngineMcpIndent, AStatementStandsBesideTheDefinitionToo) {
    serve("app/a.py", kHead + kLoad + kTwo + kTail);
    const std::string all = kHead + kLoad + kTwo;
    becomes(edit("A.two", "insert_after", "assert __module__"),
            all + "    assert __module__\n" + kTail);
    becomes(edit("A.two", "insert_after", "\ndef three(self):\n    return 3\n\nassert three"),
            all + "\n    def three(self):\n        return 3\n\n    assert three\n" + kTail);
    becomes(edit("A.two", "replace_body", "def two(self): return 2\nassert two"),
            kHead + kLoad + "\n\n    def two(self): return 2\n    assert two\n" + kTail);
    // No line of these begins a statement elsewhere.
    for (const std::string text :
         {"    print(\n1)\n", "# note\n    assert __module__\n", "    print('''\na''')\n",
          "    if __module__:\n        pass\n"}) {
        becomes(edit("A.two", "insert_after", text), all + text + kTail);
    }
    const auto r =
        edit("A.two", "insert_after", "    def three(self):\n        return 3\nassert 1");
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("`assert 1` would not be beside `two`"), std::string::npos) << r.text;
    EXPECT_EQ(slurp(repo() / "app/a.py"), all + kTail);
}

TEST_F(EngineMcpIndent, AStatementIsNotPutIntoTheFunctionBeforeIt) {
    const std::string one = "def one():\n    return 1\n";
    serve("app/b.py", one + "\n\none()\n");
    becomes(edit("one", "insert_after", "\n    print(one())"),
            one + "\nprint(one())\n" + "\n\none()\n");
}

TEST_F(EngineMcpIndent, NorIntoTheOneOverTheDefinitionItIsPutBefore) {
    const std::string one = "def one():\n    return 1\n\n\n";
    const std::string two = "def two():\n    return 2\n";
    serve("app/b.py", one + two);
    becomes(edit("two", "insert_before", "    print(1)\n"), one + "print(1)\n" + two);
}

TEST_F(EngineMcpIndent, AnIndentedTextBesideAFunctionOfTheModule) {
    const std::string one = "def one():\n    return 1\n";
    const std::string two = "\n\ndef two():\n    return 2\n";
    serve("app/b.py", one + two);
    becomes(edit("one", "insert_after", "\n\n    def mid():\n        return 9"),
            one + "\n\ndef mid():\n    return 9\n" + two);
}

// Its lines are indented by two rules, and no one shift of them puts each where it is asked for:
// `mid` went into `one`, which stands before it.
TEST_F(EngineMcpIndent, ATextThatIsHalfIndentedIsNotPutIntoAnotherFunction) {
    const std::string text = "def one():\n    return 1\n\n\ndef two():\n    return 2\n";
    const std::string both = "\n\n    def mid():\n        return 9\ndef tail(): return 0\n";
    serve("app/b.py", text);
    for (const auto& r : {edit("one", "insert_after", both), edit("two", "insert_after", both),
                          edit("two", "insert_before", both), edit("two", "replace_body", both)}) {
        EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
        EXPECT_NE(r.text.find("`mid` would be in `"), std::string::npos) << r.text;
        EXPECT_EQ(slurp(repo() / "app/b.py"), text);
    }
}

// Counter-example: what stands in no other definition is put beside one of its kind as it is given.
TEST_F(EngineMcpIndent, AFunctionInTheTextMayHaveOneOfItsOwn) {
    const std::string text = "def one():\n    return 1\n";
    const std::string both = "\n\ndef mid():\n    def low():\n        return 1\n\n    return low\n";
    serve("app/b.py", text);
    becomes(edit("one", "insert_after", both), text + both);
}

// The parser takes each of them.
TEST_F(EngineMcpIndent, AFunctionWithoutABodyIsNoPython) {
    serve("app/a.py", kHead + kLoad + kTwo + kTail);
    for (const std::string text : {"def load(self):", "def load(self):\n        # nothing yet",
                                   "    def load(self):\n  return 5"}) {
        refused(edit("A.load", "replace_body", text));
    }
}

TEST_F(EngineMcpIndent, AGodotScript) {
    serve("app/till.gd",
          "class Till:\n\tfunc load():\n\t\treturn 1\n\n\tfunc two():\n\t\treturn 2\n");
    becomes(edit("Till.load", "replace_body", "func load():\n\tvar x = 1\n\treturn x"),
            "class Till:\n\tfunc load():\n\t\tvar x = 1\n\t\treturn x\n\n\tfunc two():\n\t\treturn "
            "2\n");
}

// Counter-example: between braces it is nobody's business but the caller's.
TEST_F(EngineMcpIndent, BetweenBracesATextIsPutAsItIs) {
    serve("web/a.ts", "class A {\n  load() {\n    return 1;\n  }\n}\n");
    becomes(edit("A.load", "replace_body", "load() {\n  return 2;\n}"),
            "class A {\n  load() {\n  return 2;\n}\n}\n");
    becomes(edit("A.load", "insert_after", "two() {\n  return 2;\n}"),
            "class A {\n  load() {\n    return 1;\n  }\ntwo() {\n  return 2;\n}\n}\n");
}

} // namespace
