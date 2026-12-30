// A function that uses a symbol may write its name for something else as well: `till().undock()`
// and, beside it, `other().undock()` of a library. One edge stands for both, and a rename wrote
// both, "2 edits planned": the second is a question, and nothing else.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <map>
#include <string>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;
using Files = std::map<std::string, std::string>;

/// `@@` in `use` is the name where it is proven to be that of `handle`, `~~` where nothing is
/// known of it: on `line`, and on no other.
struct Case {
    std::string handle;
    std::string name;
    Files files;
    std::string path;
    std::string use;
    int line = 0;

    /// The file that uses it, once the proven ones are called `now`.
    std::string text(const std::string& now) const {
        std::string out = use;
        for (const auto& [mark, as] : {std::pair{"@@", &now}, std::pair{"~~", &name}}) {
            for (auto at = out.find(mark); at != std::string::npos; at = out.find(mark, at)) {
                out.replace(at, 2, *as);
            }
        }
        return out;
    }

    std::string place() const { return path + ":" + std::to_string(line); }
};

const Files kTill{{"dock/till.ts", "export class Till { undock() { return 1; } }\n"
                                   "export interface Opts { keelmark: number }\n"
                                   "export interface Row { berthing: string }\n"
                                   "export function till(): Till { return new Till(); }\n"
                                   "export function take(o: Opts) { return o; }\n"}};
const std::string kImports = "import { till, take, Row } from './till';\n"
                             "import { other, expect } from 'lib';\n";

const std::map<std::string, Case> kCases{
    {"a call",
     {"Till.undock", "undock", kTill, "dock/use.ts",
      kImports + "export function calls() {\n  till().@@();\n  other().~~();\n  till().@@();\n}\n",
      5}},
    {"a key",
     {"Opts.keelmark", "keelmark", kTill, "dock/use.ts",
      kImports + "export function keys() {\n  take({ @@: 1 });\n  expect({ ~~: 2 });\n}\n", 5}},
    {"python",
     {"Tillp.undock",
      "undock",
      {{"dock/tills.py", "class Tillp:\n    def undock(self):\n        return 1\n\n\n"
                         "def till() -> Tillp:\n    return Tillp()\n"}},
      "dock/use.py",
      "from lib import other\nfrom tills import till\n\n\ndef calls():\n    till().@@()\n"
      "    other().~~()\n",
      7}},
    {"java",
     {"Till.undock",
      "undock",
      {{"dock/Till.java", "package dock;\npublic class Till {\n"
                          "  public Till own() { return this; }\n  public void undock() {}\n}\n"}},
      "dock/Use.java",
      "package dock;\nimport lib.Other;\npublic class Use {\n  void calls(Till till) {\n"
      "    till.own().@@();\n    Other.get().~~();\n  }\n}\n",
      6}},
    {"go",
     {"Till.Undock",
      "Undock",
      {{"dock/go.mod", "module dock\n\ngo 1.21\n"},
       {"dock/till.go", "package dock\n\ntype Till struct{}\n\nfunc (t *Till) Undock() {}\n\n"
                        "func NewTill() *Till { return &Till{} }\n"}},
      "dock/use.go",
      "package dock\n\nimport \"example.com/lib\"\n\nfunc calls() {\n\tNewTill().@@()\n"
      "\tlib.Other().~~()\n}\n",
      7}},
    {"rust",
     {"Till::undock",
      "undock",
      {{"dock/Cargo.toml", "[package]\nname = \"dock\"\nversion = \"0.1.0\"\n"},
       {"dock/src/lib.rs", "pub mod till;\npub mod calls;\n"},
       {"dock/src/till.rs", "pub struct Till;\n\nimpl Till {\n    pub fn undock(&self) {}\n}\n\n"
                            "pub fn till() -> Till {\n    Till\n}\n"}},
      "dock/src/calls.rs",
      "use crate::till::till;\nuse lib::other;\n\npub fn calls() {\n    till().@@();\n"
      "    other().~~();\n}\n",
      6}},
    {"ruby",
     {"Till#undock",
      "undock",
      {{"dock/till.rb", "class Till\n  def undock\n  end\nend\n"}},
      "dock/use.rb",
      "def calls(other)\n  Till.new.@@\n  other.make.~~\nend\n",
      3}}};

class EngineMcpSameNameRename : public ulsp::test::McpFixture {
protected:
    void write(const Case& c) {
        for (const auto& [path, text] : c.files) {
            spit(repo() / path, text);
        }
        spit(repo() / c.path, c.text(c.name));
        start();
    }

    std::string rename(const Case& c, const std::string& more) {
        return call("rename", R"({"handle":")" + c.handle +
                                  R"(","new_name":"Unlock","apply":true)" + more + "}")
            .text;
    }

    /// The line that nobody knows of stops the rename and is named, and `keep` leaves it.
    void stops_and_writes_the_rest(const std::string& what) {
        const Case& c = kCases.at(what);
        write(c);
        const auto asked = rename(c, "");
        EXPECT_TRUE(asked.starts_with("status: refused\n")) << asked;
        EXPECT_NE(asked.find("- " + c.place() + "  "), std::string::npos) << asked;
        EXPECT_EQ(slurp(repo() / c.path), c.text(c.name)) << "nothing is written";
        const auto done = rename(c, R"(,"keep":[")" + c.place() + R"("])");
        EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
        EXPECT_EQ(slurp(repo() / c.path), c.text("Unlock")) << done;
    }
};

TEST_F(EngineMcpSameNameRename, ACallInTypeScript) {
    stops_and_writes_the_rest("a call");
}

TEST_F(EngineMcpSameNameRename, AKeyInTypeScript) {
    stops_and_writes_the_rest("a key");
}

TEST_F(EngineMcpSameNameRename, InPython) {
    stops_and_writes_the_rest("python");
}

TEST_F(EngineMcpSameNameRename, InJava) {
    stops_and_writes_the_rest("java");
}

TEST_F(EngineMcpSameNameRename, InGo) {
    stops_and_writes_the_rest("go");
}

TEST_F(EngineMcpSameNameRename, InRust) {
    stops_and_writes_the_rest("rust");
}

// The text of the two lines, whose receivers are written differently, proves neither: it is not
// asked of what the resolver proved.
TEST_F(EngineMcpSameNameRename, InRuby) {
    stops_and_writes_the_rest("ruby");
}

TEST_F(EngineMcpSameNameRename, RelationsOfRubySayWhichLineIsProven) {
    write(kCases.at("ruby"));
    const auto in = call("relations", R"({"handle":"Till#undock"})").text;
    EXPECT_NE(in.find("  at line 2; uncertain at line 3\n"), std::string::npos) << in;
}

// Two classes of one name in two modules: neither line is a question to the other's rename.
TEST_F(EngineMcpSameNameRename, OfTwoClassesOfOneName) {
    const std::string till = "  class Till\n    def self.undock\n    end\n  end\nend\n";
    const Case c{
        "Bank::Till.undock",
        "undock",
        {{"dock/bank.rb", "module Bank\n" + till}, {"dock/shop.rb", "module Shop\n" + till}},
        "dock/use.rb",
        "def calls\n  Bank::Till.@@\n  Shop::Till.~~\nend\n",
        3};
    write(c);
    const auto done = rename(c, "");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / c.path), c.text("Unlock")) << done;
}

// The pattern reads the member and names a variable, which the object below it is made from.
TEST_F(EngineMcpSameNameRename, AnObjectMadeOfWhatAPatternTook) {
    const auto text = [](const std::string& taken) {
        return kImports +
               "export function parts(rows: Row[]) {\n"
               "  return rows.reduce((acc: any[], { " +
               taken +
               " }: Row) => {\n    acc.push({ berthing });\n    return acc;\n  }, []);\n}\n";
    };
    const Case c{"Row.berthing", "berthing", kTill, "dock/use.ts", text("berthing"), 5};
    write(c);
    const auto asked = rename(c, "");
    EXPECT_TRUE(asked.starts_with("status: refused\n")) << asked;
    EXPECT_NE(asked.find("- dock/use.ts:5  "), std::string::npos) << asked;
    const auto done = rename(c, R"(,"keep":["dock/use.ts:5"])");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / c.path), text("Unlock: berthing")) << done;
}

// Two that are both proven, each to be of another class, are no question to either.
TEST_F(EngineMcpSameNameRename, AProvenUseOfAnotherIsLeftOut) {
    Case c = kCases.at("a call");
    c.files["dock/boat.ts"] = "export class Boat { undock() { return 2; } }\n"
                              "export function boat(): Boat { return new Boat(); }\n";
    c.use = "import { till } from './till';\nimport { boat } from './boat';\n"
            "export function calls() {\n  till().@@();\n  boat().~~();\n}\n";
    write(c);
    const auto done = rename(c, "");
    EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
    EXPECT_EQ(slurp(repo() / c.path), c.text("Unlock")) << done;
}

// What one line is proven to mean explains no other line, whoever asks: `expect({ keelmark: 2
// })` may be of the Deep that is renamed.
TEST_F(EngineMcpSameNameRename, OneProvenForAnotherSymbolExplainsNoOtherLine) {
    Case c = kCases.at("a key");
    c.files["dock/deep.ts"] = "export interface Deep { keelmark: number }\n";
    c.handle = "Deep.keelmark";
    write(c);
    const auto asked = rename(c, "");
    EXPECT_TRUE(asked.starts_with("status: refused\n")) << asked;
    EXPECT_NE(asked.find("- dock/use.ts:5  "), std::string::npos) << asked;
    EXPECT_EQ(asked.find("dock/use.ts:4"), std::string::npos) << asked;
}

// A parameter that pytest fills by its name is not the member that is written like it.
class EngineMcpFilledParameter : public EngineMcpSameNameRename {
protected:
    void stays(const std::string& fixture) {
        const auto text = [&](const std::string& name) {
            return "import pytest\n\n\nclass Quay:\n    def __init__(self):\n        self." + name +
                   " = 1\n\n\n" + fixture + "def test_it(hawser, quay: Quay):\n    print(quay." +
                   name + ")\n    print(hawser)\n";
        };
        const Case c{"Quay.hawser", "hawser", {}, "dock/test_quay.py", text("hawser"), 0};
        write(c);
        const auto done = rename(c, "");
        EXPECT_TRUE(done.starts_with("status: applied\n")) << done;
        EXPECT_EQ(slurp(repo() / c.path), text("Unlock")) << done;
    }
};

TEST_F(EngineMcpFilledParameter, WithAFixtureOfTheWorkspace) {
    stays("@pytest.fixture\ndef hawser():\n    return 1\n\n\n");
}

TEST_F(EngineMcpFilledParameter, WithOneOfAPluginThatIsNotHere) {
    stays("");
}

TEST_F(EngineMcpSameNameRename, RelationsAndExploreSayWhichLineIsProven) {
    write(kCases.at("a call"));
    const auto in = call("relations", R"({"handle":"Till.undock"})").text;
    EXPECT_NE(in.find("1 callers within 1 hop (1 certain"), std::string::npos) << in;
    EXPECT_NE(in.find("  at lines 4, 6; uncertain at line 5\n"), std::string::npos) << in;
    const auto all = call("explore", R"({"query":"Till.undock"})").text;
    EXPECT_NE(all.find("- dock/use.ts:4 in `calls`: "), std::string::npos) << all;
    EXPECT_NE(all.find("- dock/use.ts:5 in `calls` (uncertain"), std::string::npos) << all;
}

// Two of a name in a.hpp, two in b.hpp. Line 5 can mean the first two and line 6 one of them and
// both others: that `both` calls one of the two asked about is proven, and by line 5 alone.
TEST_F(EngineMcpSameNameRename, RelationsOfASetSayWhichLineMeansNothingElse) {
    write({"a.hpp:kit::open",
           "open",
           {{"dock/a.hpp", "#pragma once\nnamespace kit {\nint open(int a, int b = 0);\n"
                           "int open(long a);\n}\n"},
            {"dock/b.hpp", "#pragma once\nnamespace kit {\nint open(long a, long b);\n"
                           "int open(char a, char b);\n}\n"}},
           "dock/use.cpp",
           "#include \"a.hpp\"\n#include \"b.hpp\"\nint any();\nint both() {\n"
           "  int n = kit::open(any());\n  n += kit::open(any(), any());\n  return n;\n}\n",
           0});
    const auto in = call("relations", R"({"handle":"dock/a.hpp:kit::open"})").text;
    EXPECT_NE(in.find("(any of its 2)  at line 5; uncertain at line 6\n"), std::string::npos) << in;
}

} // namespace
