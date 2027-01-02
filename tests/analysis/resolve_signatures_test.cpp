// What a TypeScript function with several signatures gives (resolve/signatures.hpp): that of the
// first one that takes what is passed, where what is written tells which that is, and a guess
// where it does not.
#include "edge_cases.hpp"
#include "one_save.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

constexpr const char* kTypes = "export class Row { run() {} }\nexport class Desk { run() {} }\n"
                               "export class Till { run() {} }\n";

class SeveralSignatures : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(SeveralSignatures, GiveWhatTheOneThatIsMeantSays) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `body`, run in a function of another file than the signatures `of`.
EdgeCase far(const char* what, const std::string& of, const std::string& body,
             const std::string& to = "Row", const std::string& expected = "certain") {
    return {
        what,
        {{"types.ts", kTypes},
         {"find.ts", "import { Desk, Row, Till } from './types';\n" + of + "\n"},
         {"use.ts", "import * as all from './find';\nimport { Shop, find, shop } from './find';\n"
                    "import { much } from 'much';\nexport function go(on, name: string) {\n  " +
                        body + "\n}\n"}},
        "use.ts:go",
        "types.ts:" + to + ".run",
        expected};
}

/// The same where they are in the file that calls them.
EdgeCase near(const char* what, const std::string& of, const std::string& body,
              const std::string& to = "Row", const std::string& expected = "certain") {
    return {
        what,
        {{"types.ts", kTypes},
         {"use.ts", "import { Desk, Row, Till } from './types';\nimport { much } from 'much';\n" +
                        of + "\nexport function go(on, name: string) {\n  " + body + "\n}\n"}},
        "use.ts:go",
        "types.ts:" + to + ".run",
        expected};
}

const std::string kByKind = "export function find(at: string): Row;\n"
                            "export function find(at: number): Desk;\n"
                            "export function find(at: any): any { return at; }";
const std::string kByCount = "export function find(): Row;\n"
                             "export function find(at: string, all?: boolean): Desk;\n"
                             "export function find(at: string, all: boolean, more: number): Till;\n"
                             "export function find(...at: any[]): any { return at; }";
const std::string kByText = "export function find(at: 'row' | 'line'): Row;\n"
                            "export function find(at: 'desk'): Desk;\n"
                            "export function find(at: string): Till;\n"
                            "export function find(at: any): any { return at; }";

INSTANTIATE_TEST_SUITE_P(
    OfAnotherFile, SeveralSignatures,
    ::testing::Values(
        far("a text", kByKind, "find('a').run();"),
        far("and none of the other", kByKind, "find('a').run();", "Desk", "none"),
        far("a number", kByKind, "find(12).run();", "Desk"),
        far("a text that is put together", kByKind, "find(`a${on}`).run();"),
        far("a variable of a type", kByKind, "find(name).run();"),
        far("one that nobody knows", kByKind, "find(on).run();", "Row", "candidate"),
        far("through a variable", kByKind, "const one = find(12); one.run();", "Desk"),
        far("in a function in it", kByKind, "const one = find(12); [1].map(() => one.run());",
            "Desk"),
        far("two that pass the same kind", kByKind,
            "let one = find('a'); one = find('b'); one.run();"),
        far("each its own", kByKind, "find('a'); find(12).run();", "Desk"),
        far("and one that is either", kByKind, "const one = on ? find('a') : find(1); one.run();",
            "Row", "candidate"),
        far("whatever a list holds", kByKind, "find(...on).run();", "Row", "candidate"),
        far("for a type that is said", kByKind, "find<Row>('a').run();", "Row", "candidate"),
        far("nothing", kByCount, "find().run();"),
        far("one of two", kByCount, "find('a').run();", "Desk"),
        far("both", kByCount, "find('a', true).run();", "Desk"),
        far("one more", kByCount, "find('a', true, 1).run();", "Till"),
        far("one of the texts", kByText, "find('line').run();"),
        far("another", kByText, "find(\"desk\").run();", "Desk"),
        far("and any other", kByText, "find('till').run();", "Till"),
        far("one that is not written out", kByText, "find(name).run();", "Till", "candidate"),
        far("by its module", kByKind, "all.find('a').run();"),
        far("awaited",
            "export function find(at: string): Promise<Row>;\n"
            "export function find(at: number): Promise<Desk>;\n"
            "export function find(at: any): any { return at; }",
            "const one = await find('a'); one.run();")));

INSTANTIATE_TEST_SUITE_P(
    InTheirOrder, SeveralSignatures,
    ::testing::Values(far("the first that takes it",
                          "export declare function find(at: string): Row;\n"
                          "export declare function find(at: unknown): Desk;",
                          "find('a').run();"),
                      far("where another does",
                          "export declare function find(at: unknown): Desk;\n"
                          "export declare function find(at: string): Row;",
                          "find('a').run();", "Desk"),
                      far("not the second, where the first may",
                          "export declare function find(at: { a: string }): Desk;\n"
                          "export declare function find(at: unknown): Row;",
                          "find({ a: '' }).run();", "Row", "candidate"),
                      far("nor where one name is two types",
                          "export declare function find<T>(at: T, other: T): Desk;\n"
                          "export declare function find(at: string, other: number): Row;",
                          "find('a', 1).run();", "Row", "candidate"),
                      far("any type",
                          "export declare function find(at: number): Desk;\n"
                          "export declare function find<T>(at: T): Row;",
                          "find('a').run();"),
                      far("one of a kind",
                          "export declare function find<T extends number>(at: T): Desk;\n"
                          "export declare function find<T extends string>(at: T): Row;",
                          "find('a').run();"),
                      far("any number of them",
                          "export declare function find(at: number, ...more: string[]): Desk;\n"
                          "export declare function find(...at: string[]): Row;",
                          "find('a', 'b', 'c').run();"),
                      far("one that says how many",
                          "export declare function find(...at: [string, string]): Desk;\n"
                          "export declare function find(...at: string[]): Row;",
                          "find('a').run();", "Row", "candidate"),
                      far("what is `void` may be left out",
                          "export declare function find(at: string, on: void): Desk;\n"
                          "export declare function find(at: string): Row;",
                          "find('a').run();", "Row", "candidate"),
                      far("a function",
                          "export declare function find(at: string): Desk;\n"
                          "export declare function find(at: () => void): Row;",
                          "find(() => {}).run();"),
                      far("one that says what it takes, which may be of either",
                          "export declare function find(at: (n: string) => void): Desk;\n"
                          "export declare function find(at: (n: number) => void): Row;",
                          "find((n: number) => {}).run();", "Row", "candidate"),
                      far("and one that does not, of the first",
                          "export declare function find(at: (n: string) => void): Desk;\n"
                          "export declare function find(at: (n: number) => void): Row;",
                          "find((n) => {}).run();", "Desk"),
                      far("one whose answer has to fit as well, by what it is called with",
                          "export declare function find(at: (n: number) => string): Desk;\n"
                          "export declare function find(at: (n: number) => number): Row;",
                          "find((n) => 1).run();", "Desk", "candidate"),
                      far("one that takes none does not have what is called with one",
                          "export declare function find(at: (...n: []) => void): Desk;\n"
                          "export declare function find(at: (n: number) => void): Row;",
                          "find((n) => {}).run();"),
                      far("nor is it known of one that says elsewhere how many it has",
                          "export declare function find(at: (...n: Parameters<Till>) => void): "
                          "Desk;\n"
                          "export declare function find(at: (n: number) => void): Row;",
                          "find((n) => {}).run();", "Row", "candidate"),
                      far("no number is `1n`",
                          "export declare function find(at: 1n): Desk;\n"
                          "export declare function find(at: number): Row;",
                          "find(1).run();"),
                      far("nor `1n` a number",
                          "export declare function find(at: 1): Row;\n"
                          "export declare function find(at: bigint): Desk;",
                          "find(1n).run();", "Row", "candidate"),
                      far("nor what is made of them",
                          "export declare function find(at: 1): Row;\n"
                          "export declare function find(at: bigint): Desk;",
                          "find(3n * 2n).run();", "Row", "candidate"),
                      far("a list",
                          "export declare function find(at: string | number): Desk;\n"
                          "export declare function find(at: string[]): Row;",
                          "find([]).run();"),
                      far("an object of a class",
                          "export declare function find(at: string): Desk;\n"
                          "export declare function find(at: Till): Row;",
                          "find(new Map()).run();"),
                      far("null is of any type where nothing says otherwise",
                          "export declare function find(at: string): Desk;\n"
                          "export declare function find(at: null): Row;",
                          "find(null).run();", "Row", "candidate"),
                      far("nor does a parameter of that name say which",
                          "export declare function find(at: undefined): Desk;\n"
                          "export declare function find(at: string): Row;",
                          "[name].map((undefined: string) => find(undefined).run());", "Desk",
                          "candidate"),
                      far("all give one",
                          "export declare function find(at: string): Row;\n"
                          "export declare function find(at: number): Row;",
                          "find(on).run();"),
                      far("the only one, before the function",
                          "export function find(at: string): Row;\n"
                          "export function find(at: any): any { return at; }",
                          "find(on).run();")));

/// `reorderCandidates` of the compiler: a parameter that is one value and nothing else puts its
/// signature before all that have none. Each row is what tsc 5.9.3 says of it.
EdgeCase valued(const char* what, const std::string& wide, const std::string& one,
                const std::string& passed, const std::string& to = "Desk",
                const std::string& expected = "certain") {
    return far(what,
               "export declare function find(" + wide + "): Row;\nexport declare function find(" +
                   one + "): Desk;",
               "find(" + passed + ").run();", to, expected);
}

INSTANTIATE_TEST_SUITE_P(
    OneValueFirst, SeveralSignatures,
    ::testing::Values(
        valued("a text", "at: string", "at: 'a'", "'a'"),
        valued("and none of the one above", "at: string", "at: 'a'", "'a'", "Row", "none"),
        valued("another text is that one's", "at: string", "at: 'a'", "'b'", "Row"),
        valued("a number is told as one, not which", "at: any", "at: 1", "1", "Desk", "candidate"),
        valued("one below zero too", "at: number", "at: -1", "-1", "Desk", "candidate"),
        valued("`true`", "at: unknown", "at: true", "true"),
        valued("in any place", "at: string, on?: boolean", "at: string, on?: false", "'a', false"),
        valued("left out", "at: string, on?: boolean", "at: string, on?: false", "'a'"),
        valued("one of two values is none", "at: string", "at: 'a' | 'b'", "'a'", "Row"),
        // `null` is a value and `undefined` is not: which of them stands there is not told.
        valued("`null`", "at: string, on?: string", "at: string, on?: null", "'a'", "Desk",
               "candidate"),
        valued("`undefined`", "at: string, on?: string", "at: string, on?: undefined", "'a'", "Row",
               "candidate"),
        far("of two with one, as they are written",
            "export declare function find(at: string, of: 'x'): Desk;\n"
            "export declare function find(at: 'a', of: string): Row;",
            "find('a', 'x').run();", "Desk"),
        far("a method",
            "export class Shop { find(at: string): Row; find(at: 'a'): Desk;\n"
            "  find(at: any): any { return at; } }\nexport const shop = new Shop();",
            "shop.find('a').run();", "Desk"),
        near("in the file",
             "function find(at: string): Row;\nfunction find(at: 'a'): Desk;\n"
             "function find(at: any): any {}",
             "find('a').run();", "Desk")));

const std::string kShop = "export class Shop {\n  find(at: string): Row;\n"
                          "  find(at: number): Desk;\n  find(at: any): any { return at; }\n"
                          "  static find(at: string): Till;\n  static find(at: number): Desk;\n"
                          "  static find(at: any): any { return at; }\n"
                          "  own() { this.find('a').run(); }\n}\n"
                          "export const shop = new Shop();";
/// What a class declares hides what its base has, as where it declares one alone.
const std::string kBuiltOn = "import { Base } from 'base';\n"
                             "export class Shop extends Base {\n  find(at: string): Row;\n"
                             "  find(at: number): Desk;\n  find(at: any): any { return at; }\n}\n"
                             "export const shop = new Shop();";
const std::string kFace =
    "export interface Shop { find(at: string): Row; find(at: number): Desk }\n"
    "export const shop: Shop = null as any;";
const std::string kPlace = "export type Shop = { find(at: string): Row; find(at: number): Desk };\n"
                           "export const shop: Shop = null as any;";

INSTANTIATE_TEST_SUITE_P(
    OfAType, SeveralSignatures,
    ::testing::Values(
        far("a method", kShop, "shop.find('a').run();"),
        far("another of the same object", kShop, "shop.find('a'); shop.find(1).run();", "Desk"),
        far("one of the class itself", kShop, "Shop.find('a').run();", "Till"),
        far("and none of an object", kShop, "Shop.find('a').run();", "Row", "none"),
        far("beside a base that is not here", kBuiltOn, "shop.find('a').run();"),
        far("another beside that", kBuiltOn, "shop.find(1).run();", "Desk"),
        far("an interface's", kFace, "shop.find(1).run();", "Desk"),
        far("an alias's", kPlace, "shop.find(1).run();", "Desk"),
        near("a method of the file", kShop, "shop.find('a').run();"),
        near("and its own", kShop, "shop.find(1).run();", "Desk"),
        near("one of the class of the file", kShop, "Shop.find('a').run();", "Till"),
        near("an interface's of the file", kFace, "shop.find(1).run();", "Desk"),
        near("where another member stands between them",
             "export interface Shop { find(at: string): Row; shut(): void; find(at: number): Desk }"
             "\nexport const shop: Shop = null as any;",
             "shop.find(1).run();", "Row", "candidate"),
        EdgeCase{"in the class",
                 {{"types.ts", kTypes},
                  {"find.ts", "import { Desk, Row, Till } from './types';\n" + kShop}},
                 "find.ts:Shop.own",
                 "types.ts:Row.run",
                 "certain"}));

INSTANTIATE_TEST_SUITE_P(
    OfTheFile, SeveralSignatures,
    ::testing::Values(near("a text", kByKind, "find('a').run();"),
                      near("a number", kByKind, "find(12).run();", "Desk"),
                      near("each its own", kByKind, "find('a'); find(12).run();", "Desk"),
                      near("nothing", kByCount, "find().run();"),
                      near("one that nobody knows", kByKind, "find(on).run();", "Row", "candidate"),
                      near("the only one, before the function",
                           "function find(at: string): Row;\nfunction find(at: any): any {}",
                           "find('a').run();")));

const std::string kOn =
    "export interface Shop {\n  on(name: 'row', then: (one: Row) => void): this;\n"
    "  on(name: 'desk', then: (one: Desk) => void): this;\n"
    "  on(name: string, then: (...all: any[]) => void): this;\n}\n"
    "export const shop: Shop = null as any;\n"
    "export function find(name: 'row', then: (one: Row) => void): void;\n"
    "export function find(name: 'desk', then: (one: Desk) => void): void;\n"
    "export function find(...all: any[]) {}";

INSTANTIATE_TEST_SUITE_P(
    WhatTheyCallAFunctionWith, SeveralSignatures,
    ::testing::Values(
        far("by the text before it", kOn, "shop.on('row', (one) => one.run());"),
        far("of two in one file", kOn,
            "shop.on('row', () => {}); shop.on('desk', (one) => one.run());", "Desk"),
        far("and none of the other", kOn,
            "shop.on('row', () => {}); shop.on('desk', (one) => one.run());", "Row", "none"),
        far("of a function", kOn, "find('desk', (one) => one.run());", "Desk"),
        far("which one is not written", kOn, "find(name, (one) => one.run());", "Row", "candidate"),
        near("of a function of the file", kOn, "find('desk', (one) => one.run());", "Desk")));

const std::string kOnKind =
    "export interface Shop {\n  on(at: string, then: (one: Row) => void): void;\n"
    "  on(at: number, then: (one: Desk) => void): void;\n}\n"
    "export const shop: Shop = null as any;\n"
    "export function find(at: string, then: (one: Row) => void): void;\n"
    "export function find(at: number, then: (one: Desk) => void): void;\n"
    "export function find(...all: any[]) {}";

// What is passed beside the function has a type, and no text that says which signature is meant.
INSTANTIATE_TEST_SUITE_P(
    WhatTheyCallAFunctionWithByAType, SeveralSignatures,
    ::testing::Values(far("of a function", kOnKind, "find(name, (one) => one.run());"),
                      far("and none of the other", kOnKind, "find(name, (one) => one.run());",
                          "Desk", "none"),
                      far("of a method", kOnKind, "shop.on(name, (one) => one.run());"),
                      far("of the other one", kOnKind,
                          "const at: number = much(); shop.on(at, (one) => one.run());", "Desk"),
                      near("of a function of the file", kOnKind, "find(name, (one) => one.run());"),
                      far("one that nobody knows", kOnKind, "find(on, (one) => one.run());", "Row",
                          "candidate")));

// What `open` gave is read in a function that has an `open` of its own: the two are not one.
INSTANTIATE_TEST_SUITE_P(
    BesideOneOfTheSameName, SeveralSignatures,
    ::testing::Values(
        EdgeCase{"is not what the nearer one gives",
                 {{"types.ts", kTypes},
                  {"open.ts", "import { Row } from './types';\n"
                              "export function open(): Row { return new Row(); }\n"},
                  {"use.ts", "import { Desk } from './types';\nimport { open } from './open';\n"
                             "export function go() {\n  const one = open();\n"
                             "  function inner() {\n"
                             "    function open(): Desk { return new Desk(); }\n"
                             "    open();\n    one.run();\n  }\n  inner();\n}\n"}},
                 "use.ts:go.inner",
                 "types.ts:Desk.run",
                 "candidate"},
        EdgeCase{"and is read everywhere else",
                 {{"types.ts", kTypes},
                  {"open.ts", "import { Row } from './types';\n"
                              "export function open(): Row { return new Row(); }\n"},
                  {"use.ts", "import { Desk } from './types';\nimport { open } from './open';\n"
                             "const one = open();\n"
                             "export function go() { one.run(); }\n"}},
                 "use.ts:go",
                 "types.ts:Row.run",
                 "certain"}));

class ASignatureIsSaved : public ::testing::TestWithParam<test::Save> {};

TEST_P(ASignatureIsSaved, LeavesWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

// JavaScript keeps no word of what its calls pass: `find()` in it is not a call of nothing.
TEST(SeveralSignaturesInJavaScript, NothingIsToldOfACall) {
    const EdgeCase nothing{"nothing",
                           {{"types.ts", kTypes},
                            {"find.ts", "import { Desk, Row, Till } from './types';\n" + kByCount},
                            {"use.js", "import { find } from './find';\nexport function go() {\n"
                                       "  find('a').run();\n}\n"}},
                           "use.js:go",
                           "types.ts:Row.run",
                           "candidate"};
    EXPECT_EQ(test::edge(nothing), "candidate");
}

const std::string kUse = "import { find } from './find';\nexport function go() {\n"
                         "  find('a').run();\n}\n";

INSTANTIATE_TEST_SUITE_P(
    OfThoseThatACallChoseFrom, ASignatureIsSaved,
    ::testing::Values(
        test::Save{"what_one_takes",
                   {{"types.ts", kTypes},
                    {"find.ts", "import { Desk, Row } from './types';\n" + kByKind + "\n"},
                    {"use.ts", kUse}},
                   {{"find.ts", "import { Desk, Row } from './types';\n"
                                "export function find(at: number): Row;\n"
                                "export function find(at: string): Desk;\n"
                                "export function find(at: any): any { return at; }\n"}}},
        test::Save{"which_is_first",
                   {{"types.ts", kTypes},
                    {"find.ts", "import { Desk, Row } from './types';\n"
                                "export declare function find(at: string): Row;\n"
                                "export declare function find(at: any): Desk;\n"},
                    {"use.ts", kUse}},
                   {{"find.ts", "import { Desk, Row } from './types';\n"
                                "export declare function find(at: any): Desk;\n"
                                "export declare function find(at: string): Row;\n"}}},
        test::Save{"one_more_before",
                   {{"types.ts", kTypes},
                    {"find.ts", "import { Desk, Row } from './types';\n"
                                "export declare function find(at: string): Row;\n"},
                    {"use.ts", kUse}},
                   {{"find.ts", "import { Desk, Row } from './types';\n"
                                "export declare function find(at: 'a'): Desk;\n"
                                "export declare function find(at: string): Row;\n"}}},
        test::Save{"one_more_below",
                   {{"types.ts", kTypes},
                    {"find.ts", "import { Desk, Row } from './types';\n"
                                "export declare function find(at: string): Row;\n"},
                    {"use.ts", kUse}},
                   {{"find.ts", "import { Desk, Row } from './types';\n"
                                "export declare function find(at: string): Row;\n"
                                "export declare function find(at: 'a'): Desk;\n"}}}),
    [](const auto& each) { return each.param.name; });

} // namespace
