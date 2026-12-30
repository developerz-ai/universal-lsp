// One name of TypeScript is a type, a value and a namespace, each declared apart: an `interface
// Kit` beside a `const Kit`. The place of a use says which it means, and it is never the other one:
// what is called is no interface, `x: Iterable<Row>` no namespace, and a class extends a value.
#include "edge_cases.hpp"

#include <algorithm>
#include <map>
#include <ostream>
#include <string>
#include <vector>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

const std::string kKit =
    "export interface Shown { size: number }\n"
    "export const Shown = wrap((n: number) => ({ size: n }));\n"
    "export type Made = { size: number };\n"
    "export const Made = wrap((n: number) => ({ size: n }));\n"
    "export interface Pair { size: number }\n"
    "export function Pair(n: number): any { return { size: n }; }\n"
    "export namespace Iterable { export function first(all: any) { return all; } }\n"
    "export class Shape { area(): void {} }\n"
    "export namespace Shape { export const two = 2; }\n"
    "export namespace Kit { export class Tool { use(): void {} } }\n";
const std::string kImports = "import { Shown, Made, Pair, Iterable, Shape, Kit } from "
                             "'./kit';\nimport * as kit from './kit';\n";

/// What `run` of use.ts leads to by a name: `calls constant`, a `?` behind it where that is a
/// guess.
std::string meant(const std::map<std::string, std::string>& files, std::string_view name) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, files);
    const auto& resolver = g.resolver();
    const auto file = resolver.find("use.ts").value();
    const auto& facts = resolver.surface(file);
    std::vector<std::string> found;
    for (const auto& e : resolver.edges(file)) {
        if (e.from_def == extract::kNone || e.to.def == extract::kNone ||
            facts.str(facts.defs.name[e.from_def]) != "run") {
            continue;
        }
        const auto& there = resolver.surface(e.to.file);
        if (there.str(there.defs.name[e.to.def]) == name) {
            const bool guess = e.candidates != 0 || e.provenance != graph::Provenance::resolved;
            found.push_back(std::string(graph::to_string(e.kind)) + " " +
                            std::string(extract::to_string(there.defs.kind[e.to.def])) +
                            (guess ? "?" : ""));
        }
    }
    std::ranges::sort(found);
    std::string out;
    for (const auto& each : found) {
        out += (out.empty() ? "" : ", ") + each;
    }
    return out;
}

struct Use {
    const char* what;
    std::string name;
    std::string text; // of use.ts, `run` in it
    std::string expected;
};

void PrintTo(const Use& c, std::ostream* out) {
    *out << c.what;
}

class Meanings : public ::testing::TestWithParam<Use> {};

TEST_P(Meanings, AreToldApartInOneFile) {
    if (GetParam().text.find("kit.") == std::string::npos) {
        EXPECT_EQ(meant({{"use.ts", kKit + GetParam().text}}, GetParam().name),
                  GetParam().expected);
    }
}

TEST_P(Meanings, AreToldApartBehindAnImport) {
    EXPECT_EQ(meant({{"kit.ts", kKit}, {"use.ts", kImports + GetParam().text}}, GetParam().name),
              GetParam().expected);
}

/// A function `run` with `body` in it.
Use in(const char* what, const std::string& name, const std::string& body,
       const std::string& expected) {
    return {what, name, "export function run(all: any) { " + body + " }\n", expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfAValue, Meanings,
    ::testing::Values(in("a call beside an interface", "Shown", "Shown(1);", "calls constant"),
                      in("a call beside an alias", "Made", "Made(1);", "calls constant"),
                      in("a call of a function beside one", "Pair", "Pair(1);", "calls function"),
                      in("a read", "Shown", "return [Shown];", "reads constant"),
                      in("a read beside an alias", "Made", "return [Made];", "reads constant"),
                      in("what is made", "Shown", "return new Shown(1);", "instantiates constant"),
                      in("a call through the module", "Shown", "kit.Shown(1);", "calls constant"),
                      in("one beside an alias", "Made", "kit.Made(1);", "calls constant"),
                      in("a read through the module", "Made", "return [kit.Made];",
                         "reads constant"),
                      in("what is made through the module", "Shown", "return new kit.Shown(1);",
                         "reads constant")));

INSTANTIATE_TEST_SUITE_P(
    OfAType, Meanings,
    ::testing::Values(
        in("an interface beside a constant", "Shown", "const x: Shown = all;",
           "references interface"),
        in("an alias beside one", "Made", "const x: Made = all;", "references type"),
        in("no namespace: the library's type", "Iterable", "const x: Iterable<number> = all;", ""),
        in("nor one through the module", "Iterable", "const x: kit.Iterable = all;", ""),
        in("the namespace, where it is read", "Iterable", "Iterable.first(all);", "reads module"),
        in("a class beside a namespace", "Shape", "const x: Shape = all;", "references class"),
        in("what that has", "area", "const x: Shape = all; x.area();", "calls method"),
        in("a class in a namespace", "Tool", "const x: Kit.Tool = all;", "references class"),
        in("and the namespace before it", "Kit", "const x: Kit.Tool = all;", "reads module"),
        in("what a class in a namespace has", "use", "const x: Kit.Tool = all; x.use();",
           "calls method")));

INSTANTIATE_TEST_SUITE_P(
    OfABase, Meanings,
    ::testing::Values(Use{"a class beside a namespace", "Shape",
                          "export class run extends Shape {}\n", "extends class"},
                      Use{"no namespace", "Iterable",
                          "export class run implements Iterable<number> {}\n", ""},
                      Use{"nor of an interface", "Iterable",
                          "export interface run extends Iterable<number> {}\n", ""}));

/// `Till` is a class of shop.ts, and beside `run` an interface.
EdgeCase base(const char* what, const std::string& run, const std::string& to) {
    return {what,
            {{"shop.ts", "export class Till { open(): void {} static make() {} }\n"},
             {"use.ts", "import { Till } from './shop';\nsuite('one', () => {\n"
                        "  interface Till { size: number }\n  " +
                            run + "\n});\n"}},
            "use.ts:run",
            to,
            "certain"};
}

class MeaningOfAMember : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(MeaningOfAMember, IsOfItsSide) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

// `extends` of a class names a value, `implements` and an interface's `extends` a type.
INSTANTIATE_TEST_SUITE_P(
    OfABase, MeaningOfAMember,
    ::testing::Values(
        base("a class is built on the class", "class run extends Till {}", "shop.ts:Till"),
        base("what it inherits", "class Desk extends Till {}\n  function run() { Desk.make(); }",
             "shop.ts:Till.make"),
        base("what its objects do",
             "class Desk extends Till { run() { this.open(); } }\n"
             "  function run() { new Desk().open(); }",
             "shop.ts:Till.open"),
        base("and implements the interface", "class run implements Till { size = 1 }",
             "use.ts:Till"),
        base("which an interface is built on", "interface run extends Till {}", "use.ts:Till")));

/// `Money` is an interface built on `Coin`, and a constant that is given methods of the same names.
EdgeCase money(const char* what, const std::string& run, const std::string& to) {
    const std::string kinds =
        "export interface Coin { min(): this; max(): this }\n"
        "export interface Money extends Coin { own(): void }\n"
        "export const Money = make({ min() {}, max: () => 1, own() {}, more() {} });\n"
        "export function money(): Money { return null as any; }\n";
    return {what,
            {{"money.ts", kinds}, {"use.ts", "import { Money, money } from './money';\n" + run}},
            "use.ts:run",
            "money.ts:" + to,
            "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    BesideAConstant, MeaningOfAMember,
    ::testing::Values(money("a value of the type has what the interface inherits",
                            "export function run(x: Money) { x.min(); }\n", "Coin.min"),
                      money("so has what a function gives",
                            "export function run() { money().max(); }\n", "Coin.max"),
                      money("and what that gives",
                            "export function run() { money().max().min(); }\n", "Coin.min"),
                      money("the constant has its own", "export function run() { Money.more(); }\n",
                            "Money.more")));

} // namespace
