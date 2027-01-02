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

/// What `run` of use.ts leads to by a name, or the file itself where nothing is called so: `calls
/// constant`, a `?` behind it where that is a guess.
std::string meant(const std::map<std::string, std::string>& files, std::string_view name) {
    graph::CodeGraph g(parse::LanguageRegistry::builtin());
    test::load(g, files);
    const auto& resolver = g.resolver();
    const auto file = resolver.find("use.ts").value();
    const auto& facts = resolver.surface(file);
    const auto is_run = [&](extract::StrRef called) { return facts.str(called) == "run"; };
    const bool has_run = std::ranges::any_of(facts.defs.name, is_run);
    std::vector<std::string> found;
    for (const auto& e : resolver.edges(file)) {
        if (e.to.def == extract::kNone || e.kind == graph::EdgeKind::contains ||
            has_run != (e.from_def != extract::kNone) ||
            (has_run && !is_run(facts.defs.name[e.from_def]))) {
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
    ::testing::Values(
        in("a call beside an interface", "Shown", "Shown(1);", "calls constant"),
        in("a call beside an alias", "Made", "Made(1);", "calls constant"),
        in("a call of a function beside one", "Pair", "Pair(1);", "calls function"),
        in("a read", "Shown", "return [Shown];", "reads constant"),
        in("a read beside an alias", "Made", "return [Made];", "reads constant"),
        in("what is made", "Shown", "return new Shown(1);", "reads constant"),
        in("a call through the module", "Shown", "kit.Shown(1);", "calls constant"),
        in("one beside an alias", "Made", "kit.Made(1);", "calls constant"),
        in("a read through the module", "Made", "return [kit.Made];", "reads constant"),
        in("what is made through the module", "Shown", "return new kit.Shown(1);",
           "reads constant"),
        in("what a function makes", "Pair", "return new Pair(1);", "instantiates function"),
        in("the same through the module", "Pair", "return new kit.Pair(1);",
           "instantiates function"),
        in("what a class makes beside a namespace", "Shape", "return new Shape();",
           "instantiates class"),
        in("the same through the module", "Shape", "return new kit.Shape();",
           "instantiates class")));

// A module hands on all that it exports by a name. Any other use at the top of a file is of a
// value.
INSTANTIATE_TEST_SUITE_P(
    AtTheTopOfAFile, Meanings,
    ::testing::Values(
        Use{"what is given", "Shown", "wrap(Shown);\n", "reads constant"},
        Use{"what is asked", "Made", "if (Made) { wrap(1); }\n", "reads constant"},
        Use{"what is exported is both", "Shown", "export { Shown as Other };\n",
            "reads_candidate constant?, reads_candidate interface?"},
        Use{"and what is the default", "Shown", "export default Shown;\n",
            "reads_candidate constant?, reads_candidate interface?"},
        Use{"not what that is made of", "Shown", "class Till {}\nexport default new Till(Shown);\n",
            "reads constant"},
        Use{"nor what its class is given", "Shown",
            "export default class Till { static run = wrap(Shown); }\n", "reads constant"},
        Use{"known limit: this exports both too", "Shown", "export = Shown;\n", "reads constant"}));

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
                          "export interface run extends Iterable<number> {}\n", ""},
                      Use{"a function beside an interface", "Pair",
                          "export class run extends Pair {}\n", "reads function"},
                      Use{"what a constant holds", "Shown", "export class run extends Shown {}\n",
                          "reads constant"}));

/// `new Till()` of a file in JavaScript: a value is called `Till` in it, and elsewhere a class is.
EdgeCase made(const char* what, const std::string& text, const std::string& to,
              const char* expected = "certain", const std::string& from = "run") {
    return {what,
            {{"use.js", text},
             {"old.js", "function Till() { this.cash = 1; }\nmodule.exports = { Till };\n"},
             {"far.js", "class Till {}\nclass Held {}\n"}},
            "use.js:" + from,
            to,
            expected};
}

class WhatIsMade : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(WhatIsMade, IsOfTheNearestValueOfTheName) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kHides = "class Till { open() {} }\nfunction run() {\n"
                           "  function Till() { this.cash = 1; }\n  return new Till();\n}\n";
const std::string kHeld = "const Held = wrap(1);\nfunction run() { return new Held(); }\n";
const std::string kBuilt = "class Till { open() {} }\nfunction run() {\n"
                           "  function Till() {}\n  class Low extends Till {}\n  return Low;\n}\n";

INSTANTIATE_TEST_SUITE_P(
    OfJavaScript, WhatIsMade,
    ::testing::Values(
        made("a function of the file",
             "function Box() { this.n = 1; }\nfunction run() { return new Box(); }\n",
             "use.js:Box"),
        made("an imported one",
             "const { Till } = require('./old');\nfunction run() { return new Till(); }\n",
             "old.js:Till"),
        made("one of a module",
             "const old = require('./old');\nfunction run() { return new old.Till(); }\n",
             "old.js:Till"),
        made("a function that hides the class", kHides, "use.js:run.Till"),
        made("and not the class", kHides, "use.js:Till", "none"),
        made("what a constant of the file holds", kHeld, "use.js:Held"),
        made("and not a class of the name elsewhere", kHeld, "far.js:Held", "none"),
        made("the base is the nearest too", kBuilt, "use.js:run.Till", "certain", "run.Low"),
        made("and not the class that is hidden", kBuilt, "use.js:Till", "none", "run.Low")));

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
