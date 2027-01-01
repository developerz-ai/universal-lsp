// How the scan for a name's uses behaves whatever the language: what it reads, where it
// stops, and what a listed site and a rename of it come to.
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace ulsp::test {
namespace {

// rename that took it for one would break the call.
TEST_F(NameUses, AScopeThatWritesTheNameTwoWaysIsReadLineByLine) {
    load({{"app/io.py", "def load(path):\n    return path\n"},
          {"app/use.py", "import json\nfrom app import io\nfrom app.io import load\n\n\n"
                         "def f(handle, other):\n"
                         "    json.load(handle)\n"
                         "    io.load(handle)\n"
                         "    load(handle)\n"
                         "    return other.load(handle)\n"}});
    std::set<std::string> sites;
    for (const auto& s : indexer::settled_sites(*snap_, node("app/io.py:load"), {.root = repo()})) {
        sites.insert(at(s.file, s.line) + (s.certain ? "" : " open"));
    }
    EXPECT_EQ(sites, (std::set<std::string>{"app/use.py:3", "app/use.py:8", "app/use.py:9",
                                            "app/use.py:10 open"}))
        << "json is not of this workspace; `other` may be the module";
}

// `{ run }` is a key and a value: a rename keeps the one that is not the symbol's.
// A listing says "(uncertain)" of a guess and reads nothing for it; what it shows as
// certain is read either way.
TEST_F(NameUses, AGuessIsReadOnlyWhenAsked) {
    load({{"app/till.py", "class Till:\n    def close(self):\n        return 1\n"},
          {"app/use.py", "import json\n\n\ndef f(handle):\n    handle.close()\n"
                         "    json.close()\n"}});
    const auto count = [&](bool guesses) {
        return indexer::settled_sites(*snap_, node("Till.close"), {.root = repo()}, guesses).size();
    };
    EXPECT_EQ(count(true), 1U) << "json is not of this workspace";
    EXPECT_EQ(count(false), 2U);
}

TEST_F(NameUses, AShorthandIsRenamedAsAPair) {
    load({{"src/price.ts", "export function price(n: number) {\n  return n;\n}\n"
                           "export class Item {\n  cost = 1;\n}\n"},
          {"src/use.ts", "import { price } from './price';\n"
                         "export const table = { price };\n"
                         "export const list = [\n  price,\n];\n"
                         "export async function late() {\n"
                         "  const { price } = await import('./price');\n"
                         "}\n"
                         "export function f(item: Item) {\n  const { cost } = item;\n}\n"
                         "describe('a', () => {\n  const failing = () => {};\n"
                         "  run({ failing });\n});\n"
                         "let total = 1;\nexport const { rate } = later();\n"
                         "export function g(all: any) {\n  ({ total } = all);\n"
                         "  ({ total = 2 } = all);\n}\n"},
          {"src/lib.rs", "pub struct Till { drawer: u8 }\n\npub fn a(drawer: u8) -> Till {\n"
                         "    Till { drawer }\n}\n"},
          {"src/note.ts", "import { price } from './price';\n"
                          "export const after = { price /* net */ };\n"
                          "export const above = {\n  // net\n  price };\n"
                          "export const both = [/* net */ price /* net */];\n"},
          {"src/Till.cs", "class Drawer {\n  int level = 1;\n"
                          "  object A() => new { level /* cm */ };\n"
                          "  object B() => new { /* cm */ level };\n"
                          "  object C() => new { Depth = /* cm */ level };\n"
                          "  object D() => new { this.level /* cm */ };\n"
                          "  object E() => new { Depth = this.level };\n"
                          "  object F(Drawer d) => new { d?.level, d.level.Size };\n}\n"}});
    const auto spelling = [&](const std::string& spec, const std::string& path,
                              std::string_view after) {
        const auto at = slurp(repo() / path).find(after) + after.size();
        const indexer::SitePlace place{snap_->file_index(path).value(),
                                       static_cast<std::uint32_t>(at), true};
        return indexer::renamed_spellings(*snap_, node(spec), std::span(&place, 1), "fee",
                                          {.root = repo()})
            .front();
    };
    const auto renamed = [&](const std::string& spec, const std::string& path,
                             std::string_view after) { return spelling(spec, path, after).text; };
    const std::string use = "src/use.ts";
    EXPECT_EQ(renamed("src/price.ts:price", use, "import { "), "fee");
    EXPECT_EQ(renamed("src/price.ts:price", use, "table = { "), "price: fee");
    EXPECT_EQ(renamed("src/price.ts:price", use, "list = [\n  "), "fee");
    // An import statement, as the one above: the uses of the variable are renamed with it.
    EXPECT_EQ(renamed("src/price.ts:price", use, "late() {\n  const { "), "fee");
    EXPECT_EQ(renamed("Item.cost", use, "Item) {\n  const { "), "fee: cost");
    EXPECT_EQ(renamed("failing", use, "run({ "), "failing: fee");
    // The pattern fills the variable: what it is read from keeps its name.
    EXPECT_EQ(renamed("total", use, "all: any) {\n  ({ "), "total: fee");
    EXPECT_EQ(renamed("total", use, "= all);\n  ({ "), "total: fee");
    EXPECT_EQ(renamed("src/use.ts:rate", use, "export const { "), "rate: fee");
    EXPECT_EQ(renamed("Till.drawer", "src/lib.rs", "    Till { "), "fee: drawer");
    // A comment is no part of the pair, on either side.
    EXPECT_EQ(renamed("src/price.ts:price", "src/note.ts", "after = { "), "price: fee");
    EXPECT_EQ(renamed("src/price.ts:price", "src/note.ts", "// net\n  "), "price: fee");
    EXPECT_EQ(renamed("src/price.ts:price", "src/note.ts", "[/* net */ "), "fee");
    EXPECT_EQ(renamed("Drawer.level", "src/Till.cs", "A() => new { "), "level = fee");
    EXPECT_EQ(renamed("Drawer.level", "src/Till.cs", "B() => new { /* cm */ "), "level = fee");
    EXPECT_EQ(renamed("Drawer.level", "src/Till.cs", "Depth = /* cm */ "), "fee");
    // What is read through something is renamed behind that, and the member named before it.
    const auto kept = [&](std::string_view before, std::string_view read) {
        const auto each =
            spelling("Drawer.level", "src/Till.cs", std::string(before) + std::string(read));
        EXPECT_EQ(each.text, "fee") << before;
        return each.kept &&
               *each.kept == slurp(repo() / "src/Till.cs").find(before) + before.size();
    };
    EXPECT_TRUE(kept("D() => new { ", "this."));
    EXPECT_FALSE(kept("E() => new { Depth = ", "this."));
    EXPECT_TRUE(kept("F(Drawer d) => new { ", "d?."));
    EXPECT_FALSE(kept("d?.level, ", "d."));
}

TEST_F(NameUses, AStringThatSpellsTheNameIsReportedApart) {
    load({{"app/tasks.py", "def send_mail():\n    return 1\n"},
          {"app/conf.py", "TASKS = [\"app.tasks.send_mail\"]\nNOTE = \"we send_mail daily\"\n"}});
    const auto uses = scan("send_mail");
    EXPECT_TRUE(uses.unexplained.empty());
    ASSERT_EQ(uses.quoted.size(), 1U);
    EXPECT_EQ(at(uses.quoted[0].file, uses.quoted[0].line), "app/conf.py:1");
}

TEST_F(NameUses, AnOverrideAnswersForTheMethodItOverrides) {
    load({{"src/shape.ts", "export class Shape {\n  area() { return 0; }\n}\n"
                           "export class Circle extends Shape {\n  area() { return 3; }\n}\n"}});
    // The edge says it. None does of another overload of the base.
    EXPECT_EQ(unexplained("Shape.area"), std::set<std::string>{});
    EXPECT_EQ(unexplained("Circle.area"), std::set<std::string>{});
    load({{"src/shape.cs", "class Shape<T> {\n  public virtual int Area(T of) { return 0; }\n"
                           "  public virtual int Area(string of) { return 1; }\n}\n"
                           "class Circle : Shape<int> {\n"
                           "  public override int Area(int of) { return 3; }\n}\n"}});
    EXPECT_EQ(unexplained("Circle.Area"), (std::set<std::string>{"src/shape.cs:3"}));
}

TEST_F(NameUses, StopsAtTheLimitAndSaysSo) {
    load({{"src/price.ts", "export function format(n: number) {\n  return n;\n}\n"},
          {"src/App.vue", "<script lang=\"ts\">\nimport { format } from './price';\nformat(1);\n"
                          "format(2);\nformat(3);\n</script>\n"}});
    const auto uses = scan("src/price.ts:format", 2);
    EXPECT_EQ(uses.unexplained.size(), 2U);
    EXPECT_TRUE(uses.more);
    EXPECT_FALSE(scan("src/price.ts:format").more);
}

TEST_F(NameUses, AnExpiredScanIsNotComplete) {
    load({{"src/price.ts", "export function format(n: number) {\n  return n;\n}\n"}});
    const auto uses =
        indexer::unexplained_uses(*snap_, node("src/price.ts:format"),
                                  {.root = repo(), .limit = 5, .expired = [] { return true; }});
    EXPECT_FALSE(uses.complete);
}

/// What an editor holds, or an agent just wrote, is what is read.
TEST_F(NameUses, ReadsTheTextAFileHasNow) {
    load({{"app/conf.py", "LIMIT = 10\n"}, {"app/use.py", "from app.conf import LIMIT\n"}});
    const auto uses = indexer::unexplained_uses(
        *snap_, node("app/conf.py:LIMIT"),
        {.root = repo(),
         .limit = 50,
         .buffer = [](std::string_view path) -> std::optional<std::string> {
             return path == "app/use.py"
                        ? std::optional<std::string>("from app.conf import LIMIT\n\n"
                                                     "print(LIMIT)\n")
                        : std::nullopt;
         }});
    std::set<std::string> lines;
    for (const auto& use : uses.unexplained) {
        lines.insert(at(use.file, use.line) + " " + use.code);
    }
    EXPECT_TRUE(lines.contains("app/use.py:3 print(LIMIT)")) << lines.size();
}

#if !defined(_WIN32)
/// A directory that became a link since it was indexed leads out of the repository.
TEST_F(NameUses, ReadsNothingThroughALink) {
    load({{"app/tasks.py", "def send_mail():\n    return 1\n"},
          {"conf/jobs.py", "TASKS = [\"app.tasks.send_mail\"]\n"}});
    ASSERT_EQ(scan("send_mail").quoted.size(), 1U);
    const auto outside = scratch_.path() / "outside";
    fs::rename(repo() / "conf", outside);
    fs::create_directory_symlink(outside, repo() / "conf");
    EXPECT_TRUE(scan("send_mail").quoted.empty());
}
#endif

// What uses another part by its edge is a use of the symbol, for sure or maybe, and a zero
// says nothing of it: no edge has to explain it.
TEST_F(NameUses, WhatUsesAnotherPartIsToldWithIt) {
    const auto lines = [&](const std::vector<indexer::NameUse>& uses) {
        std::set<std::string> out;
        for (const auto& use : uses) {
            out.insert(at(use.file, use.line));
        }
        return out;
    };
    load({{"lib/a.rb", "class Till\n  def a; end\nend\n"},
          {"lib/b.rb", "class Till\n  def b\n    Till.new\n  end\nend\n"}});
    const auto ruby = scan("lib/a.rb:Till");
    EXPECT_EQ(lines(ruby.again), (std::set<std::string>{"lib/b.rb:1", "lib/b.rb:3"}));
    EXPECT_TRUE(ruby.unexplained.empty());
    EXPECT_EQ(scan("lib/a.rb:Till", 1).again.size(), 2U) << "half of them is no rename";
    const auto unasked = indexer::unexplained_uses(*snap_, node("lib/a.rb:Till"), {.root = repo()});
    EXPECT_TRUE(unasked.again.empty());
    EXPECT_TRUE(unasked.unexplained.empty());
    EXPECT_TRUE(unasked.complete);

    load({{"till/a.cs", "namespace Shop;\npartial class Till {\n  public Till() {}\n}\n"},
          {"till/b.cs", "namespace Shop;\npartial class Till {\n  public Till(int n) {}\n}\n"}});
    const auto csharp = scan("till/a.cs:Shop.Till");
    EXPECT_EQ(lines(csharp.along), (std::set<std::string>{"till/a.cs:3"}));
    EXPECT_EQ(lines(csharp.again), (std::set<std::string>{"till/b.cs:2", "till/b.cs:3"}));

    load({{"src/a.ts", "export interface Till {\n  a: number;\n}\nexport interface Till {\n"
                       "  b: number;\n}\nexport const open = (till: Till) => till.a;\n"}});
    const auto script = scan("src/a.ts:Till");
    EXPECT_EQ(script.along.size(), 1U);
    EXPECT_TRUE(script.again.empty());
    EXPECT_TRUE(script.unexplained.empty());
    const auto sites = indexer::settled_sites(*snap_, node("src/a.ts:Till"), {.root = repo()});
    ASSERT_EQ(sites.size(), 1U);
    EXPECT_TRUE(sites.front().certain) << "either interface is the one it means";
}

} // namespace
} // namespace ulsp::test
