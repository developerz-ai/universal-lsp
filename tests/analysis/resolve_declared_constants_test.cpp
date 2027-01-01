// Constants of TypeScript that are more than `const NAME = 1` at the top of a module: those of a
// namespace, whatever they hold, and those whose value the file cannot say, `declare const NAME:
// string` and what a `.d.ts` says of its module or of one that is no file.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class DeclaredConstants : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(DeclaredConstants, AreDefinitions) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `text` in a namespace of util.ts, and what `run` in another file uses of it.
EdgeCase in_namespace(const char* what, const std::string& text, const std::string& body,
                      const std::string& to) {
    return {
        what,
        {{"util.ts", "export namespace util {\n  " + text + "\n}\n"},
         {"use.ts", "import { util } from './util';\nexport function run() { " + body + " }\n"}},
        "use.ts:run",
        "util.ts:util." + to,
        "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    OfANamespace, DeclaredConstants,
    ::testing::Values(
        in_namespace("one of two functions",
                     "export const keys = typeof Object.keys === 'function'\n"
                     "    ? (each: any) => Object.keys(each) : (each: any) => [];",
                     "util.keys({});", "keys"),
        in_namespace("written as a type", "export const kinds = ['a'] as const;", "util.kinds;",
                     "kinds"),
        in_namespace("held against one", "export const kinds = { a: 1 } satisfies object;",
                     "util.kinds;", "kinds"),
        in_namespace("in brackets", "export const two = (1 + 1);", "util.two;", "two"),
        in_namespace("undefined", "export let last = undefined;", "util.last;", "last"),
        in_namespace("without a value", "export let last: string;", "util.last;", "last"),
        in_namespace("a `var`", "export var last = 1;", "util.last;", "last"),
        in_namespace("a function stays one", "export const load = () => 1;", "util.load();",
                     "load"),
        EdgeCase{"one that is only declared",
                 {{"use.ts", "declare namespace host { const NAME: string; }\n"
                             "export function run() { return host.NAME; }\n"}},
                 "use.ts:run",
                 "use.ts:host.NAME",
                 "certain"}));

const std::string kRepo = "export class Row { run(): void }\nexport class Other { run(): void }\n"
                          "export class Repo { find(): Row }\n";

/// `line` of a `.d.ts`, which hands on a Repo.
EdgeCase declared(const char* what, const std::string& line) {
    return {what,
            {{"db.d.ts", kRepo + line},
             {"use.ts",
              "import { repo } from './db';\nexport function run() { repo.find().run(); }\n"}},
            "use.ts:run",
            "db.d.ts:Row.run",
            "certain"};
}

/// The same of a module that is no file.
EdgeCase of_module(const char* what, const std::string& line) {
    return {
        what,
        {{"db.d.ts", "declare module 'db' {\n" + kRepo + line + "}\n"},
         {"use.ts", "import { repo } from 'db';\nexport function run() { repo.find().run(); }\n"}},
        "use.ts:run",
        "db.d.ts:db.Row.run",
        "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    WithoutAValue, DeclaredConstants,
    ::testing::Values(
        declared("a constant", "export const repo: Repo;\n"),
        declared("said to be declared", "export declare const repo: Repo;\n"),
        declared("a variable", "export declare let repo: Repo;\n"),
        declared("one that is written as a type", "export let repo = JSON.parse('') as Repo;\n"),
        declared("and a `var`", "export var repo: Repo = null!;\n"),
        of_module("a constant of a module", "export const repo: Repo;\n"),
        of_module("a variable of one", "export var repo: Repo;\n"),
        of_module("one that is not said to be handed on", "const repo: Repo;\n"),
        EdgeCase{"of the file",
                 {{"use.ts", "declare const NAME: string;\nfunction run() { return NAME; }\n"}},
                 "use.ts:run",
                 "use.ts:NAME",
                 "certain"},
        EdgeCase{
            "of a module's file",
            {{"use.ts", "declare const NAME: string;\nexport function run() { return NAME; }\n"}},
            "use.ts:run",
            "use.ts:NAME",
            "certain"},
        // Which of the scripts a page loads is not told.
        EdgeCase{"of another script",
                 {{"env.d.ts", "declare const NAME: string;\n"},
                  {"use.ts", "export function run() { return NAME; }\n"}},
                 "use.ts:run",
                 "env.d.ts:NAME",
                 "candidate"},
        EdgeCase{"a module's is its own",
                 {{"env.ts", "declare const NAME: string;\nexport const other = NAME;\n"},
                  {"use.ts", "export function run() { return NAME; }\n"}},
                 "use.ts:run",
                 "env.ts:NAME",
                 "none"}));

/// `run` calls what a class has that extends the constant `Row`.
EdgeCase base(const char* what, const std::string& row, const std::string& expected) {
    return {what,
            {{"use.ts", "export interface Row { open(): void }\n" + row +
                            "class Desk extends Row { go() {} }\n"
                            "export function run() { new Desk().open(); }\n"}},
            "use.ts:run",
            "use.ts:Row.open",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    AsABase, DeclaredConstants,
    ::testing::Values(
        base("the interface says what it makes", "declare const Row: { new (): Row };\n",
             "certain"),
        base("by a type of its own",
             "interface RowMaker { new (): Row }\ndeclare var Row: RowMaker;\n", "certain"),
        // Of a class with a base that is not known nothing is guessed: a library's has it.
        base("a number makes nothing", "const Row: number = 1;\n", "none"),
        base("nor does what may be null", "declare const Row: string | null;\n", "none"),
        base("what a function gives may make another", "const Row = mixin(Object);\n", "none"),
        base("nor is that known of a class of the file",
             "class Till { shut() {} }\nconst Row = Till;\n", "none")));

} // namespace
