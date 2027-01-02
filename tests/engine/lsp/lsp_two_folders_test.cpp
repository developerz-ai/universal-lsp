// A rename in one folder of a workspace and what another one takes of it: each has an index of its
// own, and neither says what the other's files mean. What has the name from here is named, and the
// rename does not go through; what has one of its own stops nothing.
#include "lsp_fixture.hpp"

#include <algorithm>
#include <map>
#include <ostream>
#include <string>

namespace ulsp::test {
namespace {

using Files = std::map<std::string, std::string>;

struct TwoFolders {
    std::string name;
    Files files; // below `shop` and `desk`
    std::string path;
    std::string from;  // whose first place in `path` is renamed
    std::string place; // that has the name from there; "": none has
    std::string to = "fresh";
};

void PrintTo(const TwoFolders& each, std::ostream* out) {
    *out << each.name;
}

class LspFolders : public LspFixture, public testing::WithParamInterface<TwoFolders> {
protected:
    void SetUp() override {
        for (const auto& [path, text] : GetParam().files) {
            spit(scratch_.path() / path, text);
        }
        fs::create_directories(scratch_.path() / "desk");
        start(R"(["utf-16"])", {lsp::path_to_uri(fs::canonical(scratch_.path() / "shop")),
                                lsp::path_to_uri(fs::canonical(scratch_.path() / "desk"))});
        settle_index();
    }
};

TEST_P(LspFolders, ARenameLooksAtTheOtherFolder) {
    const auto& [name, files, path, from, place, to] = GetParam();
    const auto& text = files.at(path);
    const auto doc = lsp::path_to_uri(fs::canonical(scratch_.path() / path));
    open(doc, text, "");
    const auto before = text.substr(0, text.find(from));
    auto params = at(doc, static_cast<std::uint32_t>(std::ranges::count(before, '\n')),
                     static_cast<std::uint32_t>(before.size() - (before.rfind('\n') + 1)));
    params.pop_back();
    const Reply r = request("textDocument/rename", params + R"(,"newName":")" + to + R"("})");
    if (place.empty()) {
        EXPECT_EQ(r.error(), 0) << r.message();
        return;
    }
    EXPECT_NE(r.error(), 0) << place;
    EXPECT_NE(r.message().find(place), std::string::npos) << r.message();
}

const std::string kTotal = "export function total() { return 1; }\n"
                           "export function stow() { return 2; }\n";
const std::string kTill = "export class Till {\n  load() { return 1; }\n"
                          "  go() { return this.load(); }\n}\n";
const std::string kTillPy = "class Till:\n    def load(self):\n        return 1\n";
const std::string kTotalPy = "def total():\n    return 1\n";
const std::string kTillJava = "package acme;\npublic class Till {\n"
                              "  public int load() { return 1; }\n}\n";

INSTANTIATE_TEST_SUITE_P(
    What, LspFolders,
    testing::Values(
        TwoFolders{"HandsOnAllOfAModule",
                   {{"shop/total.ts", kTotal},
                    {"desk/door.ts", "export * from '../shop/total';\n"},
                    {"desk/run.ts", "import { total } from './door';\ntotal();\n"}},
                   "shop/total.ts",
                   "total",
                   "desk/door.ts:1"},
        TwoFolders{"HandsOnAModule",
                   {{"shop/total.ts", kTotal},
                    {"desk/door.ts", "export * as shop from '../shop/total';\n"}},
                   "shop/total.ts",
                   "total",
                   "desk/door.ts:1"},
        TwoFolders{"HandsOnAllOfAnother",
                   {{"shop/total.ts", kTotal},
                    {"shop/far.ts", "export function total() { return 3; }\n"},
                    {"desk/door.ts", "export * from '../shop/far';\n"}},
                   "shop/total.ts",
                   "total",
                   ""},
        TwoFolders{"HandsOnAllPython",
                   {{"shop/a.py", kTotalPy}, {"desk/door.py", "from shop.a import *\n"}},
                   "shop/a.py",
                   "total",
                   "desk/door.py:1"},
        TwoFolders{"ImportsAnotherPython",
                   {{"shop/a.py", kTotalPy},
                    {"shop/b.py", "def total():\n    return 2\n"},
                    {"desk/run.py", "from shop.b import total\n\n\ndef go():\n"
                                    "    return total()\n"}},
                   "shop/a.py",
                   "total",
                   ""},
        TwoFolders{"ImportsOneThatMayHandItOnPython",
                   {{"shop/a.py", kTotalPy},
                    {"shop/b.py", "from .a import total\n"},
                    {"desk/run.py", "from shop.b import total\n\n\ndef go():\n"
                                    "    return total()\n"}},
                   "shop/a.py",
                   "total",
                   "desk/run.py:1"},
        TwoFolders{"ReadsAnotherOfAModule",
                   {{"shop/total.ts", kTotal},
                    {"shop/door.ts", "export function total() { return 9; }\n"},
                    {"desk/run.ts", "import * as door from '../shop/door';\n"
                                    "export const run = door.total();\n"}},
                   "shop/total.ts",
                   "total",
                   ""},
        TwoFolders{"ReadsItOfAVariableNamedAsAModule",
                   {{"shop/total.ts", kTotal},
                    {"shop/door.ts", "export function total() { return 9; }\n"},
                    {"desk/run.ts", "import * as door from '../shop/door';\n"
                                    "export const run = (door: any) => door.total();\n"}},
                   "shop/total.ts",
                   "total",
                   "desk/run.ts:2"},
        TwoFolders{"ReadsItOfAModule",
                   {{"shop/total.ts", kTotal},
                    {"desk/run.ts", "import * as door from '../shop/total';\n"
                                    "export const run = door.total();\n"}},
                   "shop/total.ts",
                   "total",
                   "desk/run.ts:2"},
        TwoFolders{"ReadsItOfWhatIsCalledAsAModule",
                   {{"shop/total.ts", kTotal},
                    {"shop/door.ts", "export function total() { return 9; }\n"},
                    {"desk/run.ts", "import * as door from '../shop/door';\n"
                                    "export const run = (door: any) => door.total();\n"}},
                   "shop/total.ts",
                   "total",
                   "desk/run.ts:2"},
        TwoFolders{
            "Overrides",
            {{"shop/till.ts", kTill},
             {"desk/low.ts", "import { Till } from '../shop/till';\n"
                             "export class Low extends Till {\n  load() { return 2; }\n}\n"}},
            "shop/till.ts",
            "load",
            "desk/low.ts:3"},
        TwoFolders{
            "OverridesBelowAnother",
            {{"shop/till.ts", kTill},
             {"desk/low.ts", "import { Till as T } from '../shop/till';\n"
                             "export class Low extends T {\n}\n"},
             {"desk/more.ts", "import { Low } from './low';\n"
                              "export class More extends Low {\n  load() { return 2; }\n}\n"}},
            "shop/till.ts",
            "load",
            "desk/more.ts:3"},
        TwoFolders{"OverridesPython",
                   {{"shop/a.py", kTillPy},
                    {"desk/low.py", "from shop.a import Till\n\n\nclass Low(Till):\n"
                                    "    def load(self):\n        return 2\n"}},
                   "shop/a.py",
                   "load",
                   "desk/low.py:5"},
        TwoFolders{"IsOverriddenPython",
                   {{"shop/a.py", kTillPy},
                    {"desk/low.py", "from shop.a import Till\n\n\nclass Low(Till):\n"
                                    "    def load(self):\n        return 2\n"}},
                   "desk/low.py",
                   "load",
                   "shop/a.py:2"},
        TwoFolders{"HasAMemberOfAnotherType",
                   {{"shop/till.ts", kTill},
                    {"desk/other.ts", "import { Till } from '../shop/till';\n"
                                      "export class Other {\n  load() { return 2; }\n}\n"
                                      "export const till = new Till();\n"}},
                   "shop/till.ts",
                   "load",
                   ""},
        TwoFolders{
            "HasTheNewName",
            {{"shop/till.ts", kTill},
             {"desk/low.ts", "import { Till } from '../shop/till';\n"
                             "export class Low extends Till {\n  fetch() { return 2; }\n}\n"}},
            "shop/till.ts",
            "load",
            "desk/low.ts:3",
            "fetch"},
        TwoFolders{"IsOfThePackageJava",
                   {{"shop/src/acme/Till.java", kTillJava},
                    {"desk/src/acme/Use.java", "package acme;\nclass Use {\n"
                                               "  int go(Till t) { return t.load(); }\n}\n"}},
                   "shop/src/acme/Till.java",
                   "load",
                   "desk/src/acme/Use.java:3"},
        TwoFolders{"IsOfAnotherPackageJava",
                   {{"shop/src/acme/Till.java", kTillJava},
                    {"desk/src/far/Use.java", "package far;\nclass Use {\n"
                                              "  int go(Lid t) { return t.load(); }\n}\n"}},
                   "shop/src/acme/Till.java",
                   "load",
                   ""},
        TwoFolders{"UsesTheNamespaceCSharp",
                   {{"shop/Till.cs", "namespace Acme;\npublic class Till {\n"
                                     "  public int Load() { return 1; }\n}\n"},
                    {"desk/Use.cs", "using Acme;\nnamespace Desk;\nclass Use {\n"
                                    "  int Go(Till t) { return t.Load(); }\n}\n"}},
                   "shop/Till.cs",
                   "Load",
                   "desk/Use.cs:4"},
        TwoFolders{"NamesTheCrateRust",
                   {{"shop/Cargo.toml", "[package]\nname = \"shop\"\nversion = \"0.1.0\"\n"},
                    {"shop/src/lib.rs", "pub fn total() -> i32 {\n    1\n}\n"},
                    {"desk/Cargo.toml", "[package]\nname = \"desk\"\nversion = \"0.1.0\"\n"},
                    {"desk/src/main.rs", "fn main() {\n    shop::total();\n}\n"}},
                   "shop/src/lib.rs",
                   "total",
                   "desk/src/main.rs:2"}),
    [](const testing::TestParamInfo<TwoFolders>& test) { return test.param.name; });

} // namespace
} // namespace ulsp::test
