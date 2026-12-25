// How the scan for a name's uses behaves whatever the language: what it reads, where it
// stops, and what a listed site and a rename of it come to.
#include "name_uses_fixture.hpp"

#include <algorithm>
#include <set>
#include <span>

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
                         "    Till { drawer }\n}\n"}});
    const auto renamed = [&](const std::string& spec, const std::string& path,
                             std::string_view after) {
        const auto at = slurp(repo() / path).find(after) + after.size();
        const indexer::SitePlace place{snap_->file_index(path).value(),
                                       static_cast<std::uint32_t>(at), true};
        return indexer::renamed_spellings(*snap_, node(spec), std::span(&place, 1), "fee",
                                          {.root = repo()})
            .front();
    };
    const std::string use = "src/use.ts";
    EXPECT_EQ(renamed("src/price.ts:price", use, "import { "), "fee");
    EXPECT_EQ(renamed("src/price.ts:price", use, "table = { "), "price: fee");
    EXPECT_EQ(renamed("src/price.ts:price", use, "list = [\n  "), "fee");
    EXPECT_EQ(renamed("src/price.ts:price", use, "late() {\n  const { "), "fee: price");
    EXPECT_EQ(renamed("Item.cost", use, "Item) {\n  const { "), "fee: cost");
    EXPECT_EQ(renamed("failing", use, "run({ "), "failing: fee");
    // The pattern fills the variable: what it is read from keeps its name.
    EXPECT_EQ(renamed("total", use, "all: any) {\n  ({ "), "total: fee");
    EXPECT_EQ(renamed("total", use, "= all);\n  ({ "), "total: fee");
    EXPECT_EQ(renamed("src/use.ts:rate", use, "export const { "), "rate: fee");
    EXPECT_EQ(renamed("Till.drawer", "src/lib.rs", "    Till { "), "fee: drawer");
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

} // namespace
} // namespace ulsp::test
