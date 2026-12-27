// The words a file's code has (extract/code_words.hpp): what a scan for a name leaves closed
// it never reads, so "no" has to be right, and "maybe" rare enough to be worth asking.
#include "analysis/extract/code_words.hpp"
#include "project.hpp"

#include <gtest/gtest.h>

#include <string>
#include <string_view>

namespace {

using namespace ulsp::analysis;

std::string words_of(std::string_view language, std::string_view text) {
    const ulsp::core::ArenaScope scope;
    const auto& registry = parse::LanguageRegistry::builtin();
    std::string words;
    const auto facts = extract::extract_file_facts(*registry.find(language), text,
                                                   {.registry = &registry,
                                                    .stop = {},
                                                    .scratch = scope.resource(),
                                                    .skip = {},
                                                    .words = &words});
    EXPECT_TRUE(facts.has_value());
    return words;
}

struct Case {
    std::string_view language;
    std::string_view text;
    std::string_view name;
    bool may_have;
};

void PrintTo(const Case& c, std::ostream* out) {
    *out << c.language << " `" << c.name << "` in: " << c.text;
}

class CodeWords : public testing::TestWithParam<Case> {};

TEST_P(CodeWords, AreWhatStandsOutsideProse) {
    const auto& c = GetParam();
    EXPECT_EQ(extract::may_have(words_of(c.language, c.text), c.name), c.may_have);
}

constexpr const char* kLostQuotes =
    "cp \"${u//'https://x/'/gs://}\" b\necho \"Couldn't\"\nopen_till\n";

// And reads on, with the strings behind that inside out.
constexpr const char* kInsideOut =
    "f() {\n  cp \"${u//'x/'/gs}\"\n  echo \"Couldn't\"\n  open_till now\n"
    "  # like BIN\"\n  tar \"$t\"\n}\n";
constexpr const char* kDocAfterAnError =
    "x = = 1\ndef f():\n    \"\"\"Shuts\n    the drawer.\n    \"\"\"\n";

INSTANTIATE_TEST_SUITE_P(
    Languages, CodeWords,
    testing::Values(
        Case{"python", "def open_till():\n    return drawer\n", "drawer", true},
        Case{"python", "def open_till():\n    return drawer\n", "open_till", true},
        Case{"python", "def open_till():\n    return drawer\n", "till", false},
        // Who is handed a `till` asks for the file by it.
        Case{"python", "@fixture(name='till')\ndef f(): ...\n", "till", true},
        // Said, not run: in a comment, a docstring, a message.
        Case{"python", "x = 1  # shuts the drawer\n", "drawer", false},
        Case{"python", "def f():\n    \"\"\"Shuts the drawer.\"\"\"\n", "drawer", false},
        Case{"python", "raise E('no drawer here')\n", "drawer", false},
        // Where the grammar lost count of the quotes, code stands in a string.
        Case{"bash", kLostQuotes, "open_till", true}, Case{"bash", kInsideOut, "open_till", true},
        Case{"bash", "echo \"now open_till\"\n", "open_till", false},
        Case{"bash", "echo \"a\nnow open_till\"\n", "open_till", false},
        // An error alone loses none.
        Case{"bash", "if x; do\necho \"now open_till\"\n", "open_till", false},
        Case{"python", kDocAfterAnError, "drawer", false},
        // A word of a list is a name, and no sentence.
        Case{"ruby", "%i[open shut].each { |m| send(m) }\n", "shut", true},
        Case{"ruby", "%w[open shut].each { |m| send(m) }\n", "shut", true},
        Case{"ruby", "puts %q[open shut]\n", "shut", false},
        Case{"perl", "my @m = qw(open shut);\n", "shut", true},
        Case{"elixir", "x = ~w(open shut)a\n", "shut", true},
        Case{"elixir", "x = ~s(open shut)\n", "shut", false},
        // What a page binds, and what it calls, from a string of Ruby.
        Case{"ruby", "x = \"a->till#open b->till#shut:once\"\n", "open", true},
        Case{"ruby", "x = \"a->till#open b->till#shut:once\"\n", "shut", true},
        Case{"ruby", "x = \"see till#shut there\"\n", "shut", false},
        Case{"ruby", "x = { onclick: \"if (1) shut()\" }\n", "shut", true},
        // A string that is a program, and a name that no sentence has by chance.
        Case{"typescript", "run('import { shutTill } from \"./a\"; 1')\n", "shutTill", true},
        Case{"typescript", "run(`const a = shut_till`)\n", "shut_till", true},
        Case{"typescript", "run('shutTill(1)')\n", "shutTill", true},
        Case{"python", "run('x = shut_till(1)')\n", "shut_till", true},
        Case{"typescript", "run('const a = shut')\n", "shut", false},
        Case{"typescript", "run('SELECT a = 1')\n", "SELECT", false},
        Case{"typescript", "log('no shutTill()')\n", "shutTill", false},
        Case{"typescript", "throw 'shutTill: no till'\n", "shutTill", false},
        Case{"typescript", "/* a = shutTill; */ f()\n", "shutTill", false},
        // YAML quotes no string that needs none.
        Case{"yaml", "a:\n  class: Shop::Till\n", "Till", true},
        Case{"yaml", "a:\n  label: Open the Till\n", "Till", false},
        // A string that is a name, whatever else is around it.
        Case{"python", "HOOK = 'app.tasks.drawer'\n", "drawer", true},
        Case{"python", "HOOK = 'app.tasks.drawer'\n", "tasks", true},
        Case{"python", "HOOK = 'drawer'  # drawer\n", "drawer", true},
        // Code in a string.
        Case{"python", "s = f'no {drawer} here'\n", "drawer", true},
        Case{"typescript", "const s = `no ${drawer} here`;\n", "drawer", true},
        Case{"typescript", "const s = `no ${1} drawer here`;\n", "drawer", false},
        Case{"rust", "/// Shuts the drawer.\nfn f() {}\n", "drawer", false},
        Case{"rust", "fn f() { log!(\"{}\", drawer) }\n", "drawer", true},
        Case{"rust", "fn f() { log!(\"a {drawer:?} b\") }\n", "drawer", true},
        Case{"rust", "fn f() { log!(\"a {x:>drawer$} b\") }\n", "drawer", true},
        Case{"rust", "fn f() { log!(\"a drawer {x}\") }\n", "drawer", false},
        Case{"cpp", "/* the drawer */\n#define SHUT(x) drawer(x)\n", "drawer", true},
        // Another language's text is prose to this one's grammar alone.
        Case{"vue", "<script>\nconst a = drawer();\n</script>\n", "drawer", true},
        Case{"ruby", "Q = <<~SQL\n  select drawer from tills\nSQL\n", "drawer", true},
        // A key is a definition, and a string to the grammar.
        Case{"yaml", "drawer: 1\n", "drawer", true},
        // A name of several words, and one of none.
        Case{"ruby", "till.empty?\n", "empty?", true},
        Case{"ruby", "send('empty?')\n", "empty?", true},
        Case{"ruby", "till.full?\n", "empty?", false},
        Case{"css", ".my-drawer { color: red }\n", "my-drawer", true},
        Case{"css", ".my-drawer { color: red }\n", "my-box", false},
        Case{"cpp", "int a = b + c;\n", "+", true}));

TEST(CodeWords, OfAFileNobodyReadAreUnknown) {
    EXPECT_TRUE(extract::may_have({}, "drawer"));
    EXPECT_FALSE(extract::may_have(words_of("python", ""), "drawer")) << "read, and it has none";
}

// The size is what it was when they counted: a smaller filter says "maybe" of names that the
// larger one ruled out, and a scan opens files for them that it did not before.
TEST(CodeWords, OfTheLanguageItselfTakeAByteAndSayNothing) {
    const auto words = words_of("python", "def f():\n    if a:\n        return b\n");
    EXPECT_EQ(words.size(), 6U); // def, f, if, a, return, b
    for (const auto* name : {"f", "a", "b"}) {
        EXPECT_TRUE(extract::may_have(words, name)) << name;
    }
    for (const auto* own : {"def", "if", "return"}) {
        EXPECT_FALSE(extract::may_have(words, own)) << own;
    }
    // One that somebody has as a name says so.
    EXPECT_TRUE(
        extract::may_have(words_of("php", "<?php $b->match(match (1) { 1 => 2 });\n"), "match"));
}

TEST(CodeWords, TakeAByteEachAndAreSeldomWrong) {
    std::string text;
    for (int i = 0; i < 2000; ++i) {
        text += "a" + std::to_string(i) + "()\n";
    }
    const auto words = words_of("python", text);
    EXPECT_EQ(words.size(), 2000U);
    int wrong = 0;
    for (int i = 0; i < 10'000; ++i) {
        ASSERT_TRUE(extract::may_have(words, "a" + std::to_string(i % 2000)));
        wrong += extract::may_have(words, "b" + std::to_string(i)) ? 1 : 0;
    }
    EXPECT_LT(wrong, 300); // 217 expected
}

} // namespace
