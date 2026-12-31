// A rename to a name that says more than what the definition is called: a word of the language, the
// name of a constructor, one that fewer code sees, one that is run without being written. Each
// left a program that did not build, or did something else, and `applied` over it.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

/// What `keep` of the places that say it does.
enum class Kept : std::uint8_t {
    nothing, // no word passes it
    meant,   // it is written, for the caller says that this is meant
    left,    // those uses are left as they are, and nobody else is in the way
};

struct NewName {
    std::string test;
    std::string handle;
    std::string now;
    std::map<std::string, std::string> files;
    std::string said;                // behind the name, in the summary; "" where it is written
    std::vector<std::string> told{}; // the places that say it: `path:line  code`
    Kept kept = Kept::nothing;
};

std::ostream& operator<<(std::ostream& out, const NewName& c) {
    return out << c.test;
}

const std::string kGoOther = "package main\n\nimport \"m/till\"\n\n"
                             "func run() int { return till.Open() }\n";

const std::vector<NewName>& cases() {
    static const std::vector<NewName> kCases{
        {"KeywordRust",
         "src/lib.rs:load",
         "type",
         {{"Cargo.toml", "[package]\nname = \"till\"\nversion = \"0.1.0\"\n"},
          {"src/lib.rs", "pub fn load() -> i32 { 1 }\n"}},
         "is a word of the language itself",
         {"src/lib.rs:1  function load"}},
        {"KeywordOfAModuleJavaScript",
         "a.mjs:load",
         "await",
         {{"a.mjs", "export function load() { return 1; }\n"}},
         "is a word of the language itself",
         {"a.mjs:1  function load"}},
        {"ConstructorJavaScript",
         "a.js:Till.load",
         "constructor",
         {{"a.js", "export class Till {\n  load() { return 1; }\n}\n"}},
         "is the language's name for the constructor of Till",
         {"a.js:2  method Till.load"}},
        {"ConstructorPython",
         "a.py:Till.load",
         "__init__",
         {{"a.py", "class Till:\n    def load(self):\n        return 1\n"}},
         "is the language's name for the constructor of Till",
         {"a.py:2  method Till.load"}},
        {"SmallLetterGo",
         "till/till.go:Open",
         "open",
         {{"go.mod", "module m\n"},
          {"till/till.go", "package till\n\nfunc Open() int { return 1 }\n"},
          {"main.go", kGoOther}},
         "is seen in its own package alone",
         {"main.go:5  func run() int { return till.Open() }"},
         Kept::left},
        {"PrivateButUsedOutsidePython",
         "a.py:A.secret",
         "__hidden",
         {{"a.py", "class A:\n    def secret(self):\n        return 1\n\n\n"
                   "print(A().secret())\n"}},
         "is `_A__hidden` to all but the code of A",
         {"a.py:6  print(A().secret())"},
         Kept::left},
        {"PrivateAndUsedByItsLongNamePython",
         "a.py:A.__secret",
         "__hidden",
         {{"a.py", "class A:\n    def __secret(self):\n        return 1\n\n\n"
                   "print(A()._A__secret())\n"}},
         "is not what `_A__secret` means",
         {"a.py:6  print(A()._A__secret())"},
         Kept::meant},
        {"ClassWithOneThatIsUsedByItsLongNamePython",
         "a.py:Till",
         "Desk",
         {{"a.py", "class Till:\n    def __load(self):\n        return 1\n\n\n"
                   "t = Till()\nprint(t._Till__load())\n"}},
         "is not what `_Till__load` means",
         {"a.py:7  print(t._Till__load())"},
         Kept::meant},
        {"RunByTheLanguagePython",
         "a.py:Till.count",
         "__len__",
         {{"a.py", "class Till:\n    def count(self):\n        return 1\n"}},
         "is run by code that does not write its name",
         {"a.py:2  method Till.count"},
         Kept::meant},
        {"RunByTheLanguageGo",
         "till/a.go:setup",
         "init",
         {{"till/a.go", "package till\n\nfunc setup() {}\n"}},
         "is run by code that does not write its name",
         {"till/a.go:3  function setup"},
         Kept::meant},
        {"RunByTheLanguageTypeScript",
         "a.ts:Till.label",
         "toString",
         {{"a.ts", "export class Till {\n  label() { return 'x'; }\n}\n"}},
         "is run by code that does not write its name",
         {"a.ts:2  method Till.label"},
         Kept::meant},
        {"RunByTheLanguageAndUsedElsewhereGo",
         "till/till.go:Open",
         "init",
         {{"go.mod", "module m\n"},
          {"till/till.go", "package till\n\nfunc Open() int { return 1 }\n"},
          {"main.go", kGoOther}},
         "is seen in its own package alone", // and without that use Go still runs it
         {"main.go:5  func run() int { return till.Open() }"}},
        {"OfAContractJava",
         "Till.java:Till.label",
         "toString",
         {{"Till.java", "class Till {\n    public String label() { return \"x\"; }\n}\n"}},
         "is what `Object` calls a method",
         {"Till.java:2  method Till.label"},
         Kept::meant},
        // Counter-examples.
        {"KeywordInSomePlacesKotlin",
         "a.kt:load",
         "open",
         {{"a.kt", "fun load() = 1\n\nfun go() = load()\n"}},
         ""},
        {"TypeOfTheLanguageTypeScript",
         "a.ts:load",
         "string",
         {{"a.ts", "export function load() { return 1; }\nload();\n"}},
         ""},
        {"MemberJavaScript",
         "a.js:Till.load",
         "delete",
         {{"a.js", "export class Till {\n  load() { return 1; }\n}\nnew Till().load();\n"}},
         ""},
        {"SmallLetterInItsPackageGo",
         "till/a.go:Open",
         "open",
         {{"till/a.go", "package till\n\nfunc Open() int { return 1 }\n"},
          {"till/b.go", "package till\n\nfunc run() int { return Open() }\n"}},
         ""},
        // Of underscores alone, it gives no member a name of its own.
        {"PrivateOfAClassWithoutLettersPython",
         "a.py:___.secret",
         "__hidden",
         {{"a.py", "class ___:\n    def secret(self):\n        return 1\n\n\n"
                   "print(___().secret())\n"}},
         ""},
        // Both classes write `_Till__load`.
        {"PrivateAndUsedInAClassOfTheSameLongNamePython",
         "a.py:Till.load",
         "__load",
         {{"a.py", "class Till:\n    def load(self):\n        return 1\n\n\nclass _Till:\n"
                   "    def go(self):\n        return Till().load()\n"}},
         ""},
        {"ClassThatKeepsTheLongNamePython",
         "a.py:Till",
         "_Till",
         {{"a.py", "class Till:\n    def __load(self):\n        return 1\n\n\n"
                   "t = Till()\nprint(t._Till__load())\n"}},
         ""},
        {"ConstructorOfAnInterfaceTypeScript",
         "a.ts:Till.load",
         "constructor",
         {{"a.ts", "export interface Till {\n  load(): number;\n}\n"}},
         ""},
        {"PrivateAndUsedInsidePython",
         "a.py:A.secret",
         "__hidden",
         {{"a.py", "class A:\n    def secret(self):\n        return 1\n\n"
                   "    def go(self):\n        return self.secret()\n"}},
         ""},
        // Of the two that the contract takes it would have the one alone.
        {"HalfOfAContractGo",
         "till/a.go:Till.Error",
         "Unwrap",
         {{"till/a.go", "package till\n\ntype Till struct{}\n\n"
                        "func (t Till) Error() string { return \"x\" }\n"}},
         ""},
        {"ThatTakesSomethingElseJava",
         "Till.java:Till.label",
         "toString",
         {{"Till.java", "class Till {\n    String label(int width) { return \"x\"; }\n}\n"}},
         ""},
    };
    return kCases;
}

class EngineMcpNewName : public McpFixture, public ::testing::WithParamInterface<NewName> {
protected:
    void SetUp() override {
        for (const auto& [path, text] : GetParam().files) {
            spit(repo() / path, text);
        }
        start();
    }

    std::string rename(const std::string& more = "") {
        return call("rename", R"({"handle":")" + GetParam().handle + R"(","new_name":")" +
                                  GetParam().now + R"(","apply":true)" + more + "}")
            .text;
    }

    void untouched() const {
        for (const auto& [path, text] : GetParam().files) {
            EXPECT_EQ(slurp(repo() / path), text) << path;
        }
    }
};

TEST_P(EngineMcpNewName, StopsWhatWouldBeSomethingElse) {
    const NewName& c = GetParam();
    const auto done = rename(R"(,"allow_heuristic":true)");
    if (c.said.empty()) {
        EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
        return;
    }
    EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
    EXPECT_NE(done.find(": `" + c.now + "` " + c.said), std::string::npos) << done;
    for (const auto& line : c.told) {
        EXPECT_NE(done.find("\n- " + line + "\n"), std::string::npos) << line << "\n in\n" << done;
    }
    EXPECT_EQ(done.find("\nnext: "), std::string::npos) << "no call gets past it\n" << done;
    untouched();
}

TEST_P(EngineMcpNewName, IsWrittenOnlyWhereItMayBeMeant) {
    const NewName& c = GetParam();
    if (c.said.empty()) {
        return;
    }
    std::string places;
    for (const auto& line : c.told) {
        places += (places.empty() ? "\"" : ",\"") + line.substr(0, line.find(' ')) + '"';
    }
    const auto done = rename(R"(,"keep":[)" + places + "]");
    if (c.kept == Kept::nothing) {
        EXPECT_TRUE(done.starts_with("status: refused\n")) << done;
        untouched();
        return;
    }
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(done.find(", as keep says that it may (") != std::string::npos, c.kept == Kept::meant)
        << done;
}

class EngineMcpNewNameTwice : public McpFixture {};

// A name may say two things, and who means the one has not said so of the other.
TEST_F(EngineMcpNewNameTwice, EachIsToldAndKeptByItself) {
    const std::string text = "class A:\n    def __secret(self):\n        return 1\n\n\n"
                             "print(A()._A__secret())\n";
    spit(repo() / "a.py", text);
    start();
    const std::string ask = R"({"handle":"a.py:A.__secret","new_name":"__len__","apply":true)";
    const auto one = call("rename", ask + R"(,"keep":["a.py:6"]})").text;
    EXPECT_TRUE(one.starts_with("status: refused\n")) << one;
    EXPECT_NE(one.find(": `__len__` is run by code that does not write its name"),
              std::string::npos)
        << one;
    EXPECT_EQ(slurp(repo() / "a.py"), text);
    const auto both = call("rename", ask + R"(,"keep":["a.py:6","a.py:2"]})").text;
    EXPECT_TRUE(both.starts_with("status: applied\n")) << both;
}

INSTANTIATE_TEST_SUITE_P(Each, EngineMcpNewName, ::testing::ValuesIn(cases()),
                         [](const auto& made) { return made.param.test; });

} // namespace
} // namespace ulsp::test
