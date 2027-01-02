// A new name that means something else already where the old one is used: `total() + sum` of a
// function that takes a `sum` would call its parameter, and no compiler has to say so. Nor where an
// overload fits a call better. The index tells it of the files that are as it read them, and the
// text of a buffer of itself.
#include "lsp_unsaved_fixture.hpp"

#include <map>
#include <ostream>
#include <string>
#include <utility>

namespace ulsp::test {
namespace {

using Files = std::map<std::string, std::string>;

struct Hidden {
    std::string name;
    Files files; // all of them open
    std::pair<std::string, std::string> from;
    std::string to;
    std::string place; // that has the new name; "": nothing is in the way
};

void PrintTo(const Hidden& hidden, std::ostream* out) {
    *out << hidden.name;
}

const Files kScript{{"bay/a.ts", "export function total() { return 1; }\n"},
                    {"bay/b.ts", "import { total } from './a';\n"
                                 "export function go(sum: number) {\n  return total() + sum;\n}\n"
                                 "export function other(fee: number) {\n  return fee;\n}\n"
                                 "export const len = total() + parseInt('1');\n"}};
const Files kPython{{"cove/a.py", "def total():\n    return 1\n"},
                    {"cove/b.py", "from cove.a import total\n\n\ndef go(sum_):\n"
                                  "    return total() + sum_\n\n\ndef other(fee):\n    return fee\n"
                                  "\n\ndef more(x):\n    return total() + len(x)\n"}};
const Files kGo{{"go.mod", "module x\n"},
                {"port/a.go", "package port\n\nfunc total() int { return 1 }\n"},
                {"port/b.go",
                 "package port\n\nfunc Go(sum int) int {\n\treturn total() + sum\n}\n\n"
                 "func Other(fee int) int { return fee }\n"}};
const Files kJava{{"quay/Till.java", "package quay;\nclass Till {\n  int total = 1;\n"
                                     "  int go(int sum) {\n    return total + sum;\n  }\n"
                                     "  int other(int fee) { return fee; }\n}\n"}};
const Files kRust{{"hold/Cargo.toml", "[package]\nname = \"hold\"\nversion = \"0.1.0\"\n"},
                  {"hold/src/lib.rs", "fn total() -> i32 { 1 }\n"
                                      "pub fn go(sum: fn() -> i32) -> i32 {\n"
                                      "    total() + sum()\n}\n"
                                      "pub fn other(fee: i32) -> i32 { fee }\n"}};

// `load("a")` runs the other one then: it fits the argument better.
const Files kOverload{{"quay/Till.java", "package quay;\nclass Till {\n"
                                         "  int load(Object a) { return 1; }\n"
                                         "  int fetch(String a) { return 2; }\n"
                                         "  int stow(String a, int b) { return 3; }\n"
                                         "  int go() { return load(\"a\"); }\n}\n"}};
const Files kOverloadAbove{{"quay/Base.java", "package quay;\nclass Base {\n"
                                              "  int fetch(String a) { return 2; }\n"
                                              "  int stow(String a, int b) { return 3; }\n}\n"},
                           {"quay/Till.java", "package quay;\nclass Till extends Base {\n"
                                              "  int load(Object a) { return 1; }\n"
                                              "  int go() { return load(\"a\"); }\n}\n"}};
// What a type has itself wins over what a trait gives it.
const Files kInherent{{"hold/Cargo.toml", "[package]\nname = \"hold\"\nversion = \"0.1.0\"\n"},
                      {"hold/src/lib.rs", "pub trait Load {\n    fn load(&self) -> i32;\n}\n"
                                          "pub struct Till;\nimpl Load for Till {\n"
                                          "    fn load(&self) -> i32 {\n        1\n    }\n}\n"
                                          "impl Till {\n    pub fn fetch(&self) -> i32 {\n"
                                          "        2\n    }\n}\n"
                                          "pub fn go(till: Till) -> i32 {\n"
                                          "    till.load() + till.fetch()\n}\n"}};

class LspHiddenName : public LspBuffers, public testing::WithParamInterface<Hidden> {
protected:
    void SetUp() override {} // once it is told what is saved

    void asks() {
        const auto& [name, files, from, to, place] = GetParam();
        const Loc at = spot(from.first, from.second);
        const auto& [path, line, character] = at;
        const Reply r = request("textDocument/rename",
                                R"({"textDocument":{"uri":")" + uri(path) + R"("},"position":)" +
                                    position(line, character) + R"(,"newName":")" + to + R"("})");
        if (place.empty()) {
            EXPECT_EQ(r.error(), 0) << r.message();
            return;
        }
        EXPECT_NE(r.error(), 0) << dump(r);
        EXPECT_NE(r.message().find("is something else there already"), std::string::npos)
            << r.message();
        EXPECT_NE(r.message().find("/" + place), std::string::npos) << r.message();
    }
};

TEST_P(LspHiddenName, WhereTheIndexHasTheText) {
    show(GetParam().files);
    asks();
}

// A line more at the end of each: nothing means another thing for it.
TEST_P(LspHiddenName, WhereNobodySavedIt) {
    show(GetParam().files);
    for (const auto& [path, text] : GetParam().files) {
        if (!path.ends_with(".mod") && !path.ends_with(".toml")) {
            edit(path, text, text + "\n");
        }
    }
    asks();
}

INSTANTIATE_TEST_SUITE_P(
    EachLanguage, LspHiddenName,
    testing::Values(
        Hidden{"ScriptParameter", kScript, {"bay/a.ts", "total"}, "sum", "bay/b.ts:2"},
        Hidden{"ScriptGlobal", kScript, {"bay/a.ts", "total"}, "parseInt", "bay/b.ts:8"},
        Hidden{"ScriptFree", kScript, {"bay/a.ts", "total"}, "fee", ""},
        Hidden{"PythonParameter", kPython, {"cove/a.py", "total"}, "sum_", "cove/b.py:4"},
        Hidden{"PythonBuiltin", kPython, {"cove/a.py", "total"}, "len", "cove/b.py:13"},
        Hidden{"PythonFree", kPython, {"cove/a.py", "total"}, "fee", ""},
        Hidden{"GoParameter", kGo, {"port/a.go", "total"}, "sum", "port/b.go:3"},
        Hidden{"GoFree", kGo, {"port/a.go", "total"}, "fee", ""},
        Hidden{"JavaParameter", kJava, {"quay/Till.java", "total"}, "sum", "quay/Till.java:4"},
        Hidden{"JavaFree", kJava, {"quay/Till.java", "total"}, "fee", ""},
        Hidden{"RustParameter", kRust, {"hold/src/lib.rs", "total"}, "sum", "hold/src/lib.rs:2"},
        Hidden{"RustFree", kRust, {"hold/src/lib.rs", "total"}, "fee", ""},
        Hidden{"Overload", kOverload, {"quay/Till.java", "load"}, "fetch", "quay/Till.java:4"},
        Hidden{"OverloadOfOneMore", kOverload, {"quay/Till.java", "load"}, "stow", ""},
        Hidden{"OverloadAbove",
               kOverloadAbove,
               {"quay/Till.java", "load"},
               "fetch",
               "quay/Base.java:3"},
        Hidden{"OverloadOfOneMoreAbove", kOverloadAbove, {"quay/Till.java", "load"}, "stow", ""},
        Hidden{
            "RustInherent", kInherent, {"hold/src/lib.rs", "load"}, "fetch", "hold/src/lib.rs:11"}),
    [](const testing::TestParamInfo<Hidden>& test) { return test.param.name; });

class LspHiddenInATypedText : public LspBuffers {
protected:
    void SetUp() override { show({{"bay/a.ts", "export function total() { return 1; }\n"}}); }

    void taken_for(const Loc& from, const std::string& place) {
        EXPECT_EQ(renamed(from), std::nullopt);
        const auto why = refusal(from);
        EXPECT_NE(why.find("is something else there already"), std::string::npos) << why;
        EXPECT_NE(why.find("/" + place), std::string::npos) << why;
    }
};

TEST_F(LspHiddenInATypedText, InAFileThatWasNeverSaved) {
    create("bay/b.ts", "import { total } from './a';\n"
                       "export function go(fee: number) { return total() + fee; }\n");
    const auto total = spot("bay/a.ts", "total");
    EXPECT_EQ(renamed(total), std::optional(all_of("total"))) << refusal(total);
    edit("bay/b.ts", "go(fee: number) { return total() + fee",
         "go(fresh: number) { return total() + fresh");
    taken_for(total, "bay/b.ts:2");
}

TEST_F(LspHiddenInATypedText, OfAFunctionThatWasTyped) {
    edit("bay/a.ts", "export function total",
         "function late() { return 2; }\n"
         "export function go(fee: number) { return late() + fee; }\nexport function total");
    const auto late = spot("bay/a.ts", "late");
    EXPECT_EQ(renamed(late), std::optional(all_of("late"))) << refusal(late);
    edit("bay/a.ts", "go(fee: number) { return late() + fee",
         "go(fresh: number) { return late() + fresh");
    taken_for(late, "bay/a.ts:2");
}

} // namespace
} // namespace ulsp::test
