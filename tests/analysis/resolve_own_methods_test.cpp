// What a method takes of an object or a function that a method beside it hands to it: the file
// says both, and the parameter is meant as it is written (Solver::read_parameter). Where the type
// engine has no type for what is written, or counts another place, the resolver reads it.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class OwnMethods : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(OwnMethods, TakeWhatTheySay) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `take`, which takes `parameters`, is given `value` by a method of its class.
EdgeCase take(const char* what, const std::string& parameters, const std::string& value,
              const std::string& to = "types.ts:Row.id", const std::string& body = "",
              const std::string& expected = "certain") {
    return {what,
            {{"types.ts", "export interface Row { id: string; run(): void }\n"
                          "export interface Desk { row?: { near: string } }\n"},
             {"use.ts", "import type { Desk, Row } from './types';\n"
                        "type Fail = { kind: 'a'; seq: number } | { kind: 'b'; skipped: number };\n"
                        "class Shelf {\n  id = '';\n  take" +
                            parameters + ": void { " + body + " }\n  go() { this.take(" + value +
                            "); }\n}\n"}},
            "use.ts:Shelf.go",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    AnObject, OwnMethods,
    ::testing::Values(take("a parameter", "(row: Row)", "{ id: '' }"),
                      take("one that may be left out", "(row?: Row)", "{ id: '' }"),
                      take("one that may be null", "(row: Row | null)", "{ id: '' }"),
                      take("one of two types", "(f: Fail)", "{ kind: 'b', skipped: 1 }",
                           "use.ts:Fail.skipped"),
                      take("all that follow", "(...rows: Row[])", "{ id: '' }"),
                      take("all that follow, an Array", "(...rows: Array<Row>)", "{ id: '' }"),
                      take("all that follow, behind another",
                           "(n: number, ...rows: ReadonlyArray<Row>)", "1, { id: '' }"),
                      take("a list", "(rows: Row[])", "[{ id: '' }]"),
                      take("one that the body gives another value", "(row: Row)", "{ id: '' }",
                           "types.ts:Row.id", "let x = row; x = { ...x, id: '' };"),
                      take("a T that says what it is", "<T extends Row>(row: T)", "{ id: '' }"),
                      take("behind what `this` is", "(this: Shelf, row: Row)", "{ id: '' }"),
                      take("and it is not `this`", "(this: Shelf, row: Row)", "{ id: '' }",
                           "use.ts:Shelf.id", "", "none"),
                      take("the type of a member", "(row?: Desk['row'])", "{ near: '' }",
                           "types.ts:Desk.row.near")));

INSTANTIATE_TEST_SUITE_P(
    AFunction, OwnMethods,
    ::testing::Values(take("written in place", "(f: (row: Row) => void)", "(row) => row.run()",
                           "types.ts:Row.run"),
                      take("that may be missing", "(f: ((row: Row) => void) | undefined)",
                           "(row) => row.run()", "types.ts:Row.run"),
                      take("behind another", "(n: number, f: (row: Row) => void)",
                           "1, (row) => row.run()", "types.ts:Row.run")));

} // namespace
