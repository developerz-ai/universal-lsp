// What says its type in TypeScript keeps it: a field that the constructor gives a value, wherever
// it is declared (Doubts::bare); a name with a written type, whatever stands beside it in a list or
// in a variable (Binding::copied); what a method takes, null too, for the function that is assigned
// to it (Expected::handed_to); a member that a class here has of its base, whatever is written to
// it (Solver::adds_member).
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class KeptTypes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(KeptTypes, SayWhatIsMeant) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// `body` runs a `Row`, imported beside a `Desk` that has the same members.
EdgeCase row(const char* what, const std::string& body, const std::string& from = "go",
             const std::string& expected = "certain", const std::string& to = "Row") {
    return {what,
            {{"types.ts", "export class Row { run() {} }\nexport class Desk { run() {} }\n"
                          "export interface Held { get(): Row }\n"},
             {"use.ts", "import { Desk, Held, Row } from './types';\nimport { far } from 'far';\n" +
                            body + "\n"}},
            "use.ts:" + from,
            "types.ts:" + to + ".run",
            expected};
}

/// A class whose constructor does `makes`, and that declares `after` behind its methods.
std::string shelf(const std::string& makes, const std::string& after) {
    return "class Shelf {\n  constructor() { " + makes + " }\n  go() { this.row.run(); }\n  " +
           after + "\n}";
}

INSTANTIATE_TEST_SUITE_P(
    AFieldWithoutAType, KeptTypes,
    ::testing::Values(
        row("behind the constructor", shelf("this.row = new Row();", "private readonly row;"),
            "Shelf.go"),
        row("and a function is in it",
            shelf("this.row = new Row(); const f = () => { };", "private readonly row;"),
            "Shelf.go"),
        row("and one is in a method",
            shelf("this.row = new Row();", "size() { const f = () => { }; }\n  readonly row;"),
            "Shelf.go"),
        row("that nothing writes", shelf("const f = () => { };", "row;"), "Shelf.go", "candidate"),
        row("that has one of two",
            shelf("this.row = new Row(); const f = () => { };",
                  "set() { this.row = new Desk(); }\n  row;"),
            "Shelf.go", "candidate")));

INSTANTIATE_TEST_SUITE_P(
    AWrittenOne, KeptTypes,
    ::testing::Values(
        row("in a list with what is not known",
            "function go(row: Row) { const all = [far(), row]; row.run(); }"),
        row("in one with something else",
            "function go(row: Row) { const all = [new Map(), row]; row.run(); }"),
        row("in one that is handed on",
            "function go(held: Held) {\n  const row: Row = { ...held.get() };\n"
            "  const all = { rows: far([held.get(), row]) }; row.run(); }"),
        row("in lists in a list",
            "function go(row: Row) { new Map([['a', far()], ['b', row]]); row.run(); }"),
        row("in objects in a list",
            "function go(row: Row) { const all = [{ row }, { row: far() }]; row.run(); }"),
        row("that may be missing",
            "function go(row?: Row) { const all = [far(), row]; row?.run(); }"),
        row("in a variable that had what is not known",
            "function go(row: Row) { let one = far(); one = row; row.run(); }"),
        row("in a variable that had something else",
            "function go(row: Row) { let one = new Map(); one = row; row.run(); }"),
        row("that is called as Python's class is, and has another value",
            "function go() { let cls: Row = new Row(); cls = new Row(); const one = cls; "
            "one.run(); }"),
        row("and the variable has one of two",
            "function go(row: Row) { let one = row; one = new Desk(); one.run(); }", "go", "none"),
        row("and the list as well",
            "function go(row: Row, desk: Desk) { const all = [desk, row]; all[0].run(); }", "go",
            "candidate")));

/// `take`, which takes `parameters`, is `given` another function.
EdgeCase assigned(const char* what, const std::string& parameters, const std::string& given,
                  const std::string& how = "class") {
    const auto body = how == "class" ? " { }" : ";";
    return row(what,
               how + " Shelf { take(" + parameters + ")" + body +
                   " }\nfunction go(shelf: Shelf) { shelf.take = " + given + "; }",
               "go.take");
}

INSTANTIATE_TEST_SUITE_P(
    AFunctionThatIsAssigned, KeptTypes,
    ::testing::Values(
        assigned("to a method", "row: Row", "(row) => { row.run(); }"),
        assigned("and it may get null", "row: Row | null", "(row) => { if (row) { row.run(); } }"),
        assigned("or nothing", "row?: Row", "(row) => { row?.run(); }"),
        assigned("behind another", "at: string, row?: Row", "async (_at, row) => { row?.run(); }"),
        assigned("to an interface's", "row: Row | undefined, at: string",
                 "(row, at) => { if (row) { row.run(); } }", "interface"),
        assigned("and takes less", "row: Row | undefined, at: string",
                 "(row) => { if (row) { row.run(); } }")));

/// `body`, with a `Shop` of another file that has rows, a row and a first one of all.
EdgeCase shop(const char* what, const std::string& body, const std::string& from = "go",
              const std::string& to = "Row", const std::string& expected = "certain") {
    auto c = row(what, "import { Best, Shop } from './shop';\n" + body, from, expected, to);
    c.files["shop.ts"] = "import { Row } from './types';\n"
                         "export class Best extends Row { run() {} }\n"
                         "export class Shop { rows: Row[]; row: Row; static first: Row; }\n";
    if (to == "Best") {
        c.to = "shop.ts:Best.run";
    }
    return c;
}

/// A shop of this file whose class says no more, and who writes its rows; `let` has another type.
std::string here(const std::string& rows) {
    return "class Here extends Shop { }\nclass Desks {\n  private here: Here;\n"
           "  go() { this.here.rows[0].run(); }\n  set(rows: Row[]) { this.here.rows = " +
           rows + "; }\n  size() { const f = () => 1; let all = far(); all = this.here.rows; }\n}";
}

const std::string kRowOfHere = "class Here extends Shop { }\n"
                               "function set(here: Here) { here.row = new Best(); }\n"
                               "function go(here: Here) { here.row.run(); }";
const std::string kMadeInHere = "class Here extends Shop {\n"
                                "  constructor() { super(); this.row = new Best(); }\n"
                                "  size() { const f = () => 1; }\n  go() { this.row.run(); }\n}";
const std::string kOfABaseHere = "class Desk0 { row: Row; }\nclass Here extends Desk0 {\n"
                                 "  constructor() { super(); this.row = new Best(); }\n"
                                 "  size() { const f = () => 1; }\n  go() { this.row.run(); }\n}";
const std::string kFirst = "class Here extends Shop {\n"
                           "  static set() { Here.first = new Best(); const f = () => 1; }\n"
                           "  go() { Here.first.run(); }\n}";

INSTANTIATE_TEST_SUITE_P(
    AWriteDeclaresNothing, KeptTypes,
    ::testing::Values(
        shop("a list of a written type", here("rows"), "Desks.go"),
        shop("a list that a cast types", here("(rows as Row[])"), "Desks.go"),
        shop("an object of a class below", kRowOfHere),
        shop("which is not what it is", kRowOfHere, "go", "Best", "none"),
        shop("in the constructor", kMadeInHere, "Here.go"),
        shop("and not of that class", kMadeInHere, "Here.go", "Best", "none"),
        shop("to a member of a base in this file", kOfABaseHere, "Here.go"),
        shop("nor of that class", kOfABaseHere, "Here.go", "Best", "none"),
        shop("to a static one", kFirst, "Here.go", "Best", "candidate"),
        shop("but a field that stands below has it",
             "class Here extends Shop {\n  constructor() { super(); this.own = new Row(); }\n"
             "  go() { const f = () => this.own; f().run(); }\n  private readonly own;\n}",
             "Here.go"),
        shop("and one below that says its type",
             "class Here extends Shop {\n  constructor() { super(); this.own = far(); }\n"
             "  go() { const f = () => this.own; f().run(); }\n  private own: Row;\n}",
             "Here.go"),
        shop("whatever is written before it",
             "class Here extends Shop {\n  constructor() { super(); this.own = new Desk(); }\n"
             "  size() { const f = () => 1; }\n  go() { this.own.run(); }\n"
             "  private own: Row;\n}",
             "Here.go"),
        shop("a static one too",
             "class Here {\n  static set() { Here.own = far(); const f = () => 1; }\n"
             "  go() { Here.own.run(); }\n  private static own: Row;\n}",
             "Here.go"),
        shop("and what a class without a base does not list",
             "class Here {\n  constructor() { this.own = new Row(); }\n"
             "  go() { this.own.run(); }\n}",
             "Here.go")));

// Which of two signatures a call means the types of its arguments say, which are not compared.
INSTANTIATE_TEST_SUITE_P(
    OneOfTwoSignatures, KeptTypes,
    ::testing::Values(
        row("is not the first",
            "async function go(on: boolean) { const row = await find('a', on); row.run(); }\n"
            "function find(at: string, on?: false): Desk;\n"
            "function find(at: string, on?: boolean): Promise<Row>;\n"
            "function find(at: string, on?: boolean): Promise<Row> | Desk { return far(at, on); }",
            "go", "candidate", "Desk")));

} // namespace
