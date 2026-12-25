// TypeScript and JavaScript: a value taken out of a library type (the plugins' `types.wrappers`)
// keeps its type, by `await`, a loop, an index, a method, a callback's parameter, in every
// file; `Partial<Row>` has the members of a `Row`. A type of the workspace called `Promise` or
// `Partial` is that type.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class LibraryTypes : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(LibraryTypes, HandOnWhatTheyHold) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kRows =
    "export class Row { constructor(public near: Row) {} grade() { return 1; } }\n"
    "export interface Shelf { rows: Row[]; byId: Map<string, Row>; next(): Promise<Row>;\n"
    "  frozen: readonly Row[]; some: Partial<Row>; late: Promise<Row[]> }\n"
    "export async function load(): Promise<Row> { throw 0; }\n"
    "export async function open() { return new Row(null!); }\n"
    "export function all(): Row[] { return []; }\n"
    "export function frozen(): readonly Row[] { return []; }\n"
    "export function late(): Promise<Row[]> { throw 0; }\n"
    "export class Lazy extends Row { then(f: (n: number) => void) { f(1); } }\n";

EdgeCase ts(const char* what, const std::string& body, const std::string& parameters = {},
            const std::string& expected = "certain", const std::string& before = {}) {
    return {what,
            {{"rows.ts", kRows},
             {"use.ts",
              "import { all, frozen, late, Lazy, load, open, Row, type Shelf } from './rows';\n" +
                  before + "export async function run(" + parameters + ") { " + body + " }\n"}},
            "use.ts:run",
            "rows.ts:Row.grade",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Await, LibraryTypes,
    ::testing::Values(
        ts("a call", "const r = await load(); r.grade();"),
        ts("in a chain", "(await load()).grade();"),
        ts("a result that is not written", "const r = await open(); r.grade();"),
        ts("the result of a function here", "const r = await mine(); r.grade();", "", "certain",
           "async function mine() { return new Row(null!); }\n"),
        ts("a promise that a function here hands on", "(await mine()).grade();", "", "certain",
           "async function mine() { return load(); }\n"),
        ts("a method's", "const r = await s.next(); r.grade();", "s: Shelf"),
        ts("a parameter", "const r = await p; r.grade();", "p: Promise<Row>"),
        ts("what is no promise", "const r = await p; r.grade();", "p: Row"),
        ts("what has a then of its own", "const r = await p; r.grade();", "p: Lazy", "candidate"),
        ts("then", "load().then((r) => r.grade());"),
        ts("why a promise failed is no row", "load().then((r) => r.near, (e) => e.grade());", "",
           "candidate"),
        ts("a list that is awaited", "for (const r of await late()) r.grade();"),
        ts("one of a list that is awaited", "(await late())[0].grade();"),
        ts("a member of what is awaited", "const { near } = await load(); near.grade();"),
        ts("a promise is no row", "load().grade();", "", "none")));

/// `made()` of a file between the two, whose result nobody wrote.
EdgeCase through(const char* what, const std::string& body) {
    return {what,
            {{"rows.ts", kRows},
             {"made.ts", "import { load, Row, type Shelf } from './rows';\n"
                         "export async function made(s: Shelf) { return " +
                             body + "; }\n"},
             {"use.ts", "import { made } from './made';\n"
                        "export async function run() { (await made(null!)).grade(); }\n"}},
            "use.ts:run",
            "rows.ts:Row.grade",
            "certain"};
}

INSTANTIATE_TEST_SUITE_P(AsyncResults, LibraryTypes,
                         ::testing::Values(through("an object of another file's", "new Row(null!)"),
                                           through("another file's promise", "load()"),
                                           through("what it has awaited", "await load()"),
                                           through("a method's promise", "s.next()")));

INSTANTIATE_TEST_SUITE_P(
    Lists, LibraryTypes,
    ::testing::Values(
        ts("a loop over a call", "for (const r of all()) r.grade();"),
        ts("a loop over a read-only list", "for (const r of rows) r.grade();",
           "rows: readonly Row[]"),
        ts("over one of another file", "for (const r of frozen()) r.grade();"),
        ts("over a member", "for (const r of s.rows) r.grade();", "s: Shelf"),
        ts("over a read-only member", "for (const r of s.frozen) r.grade();", "s: Shelf"),
        ts("over a copy", "for (const r of all().slice(1)) r.grade();"),
        ts("over a map's values", "for (const r of s.byId.values()) r.grade();", "s: Shelf"),
        ts("over a set", "for (const r of rows) r.grade();", "rows: Set<Row>"),
        ts("an index", "all()[0].grade();"),
        ts("one of a member", "s.rows[0].grade();", "s: Shelf"),
        ts("map", "all().map((r) => r.grade());"),
        ts("map, no parentheses", "all().map(r => r.grade());"),
        ts("forEach on a member", "s.rows.forEach((r) => { r.grade(); });", "s: Shelf"),
        ts("filter", "rows.filter((r) => r.grade() > 1);", "rows: Row[]"),
        ts("taken apart", "all().map(({ near }) => near.grade());"),
        ts("a map's value", "s.byId.get('a')?.grade();", "s: Shelf"),
        ts("a map's value for certain", "m.get('a')!.grade();", "m: Map<string, Row>"),
        ts("the index is no row", "all().map((r, i) => i.grade());", "", "candidate"),
        ts("a list is no row", "all().grade();", "", "none")));

INSTANTIATE_TEST_SUITE_P(
    SameMembers, LibraryTypes,
    ::testing::Values(ts("Partial", "r.grade?.();", "r: Partial<Row>"),
                      ts("Readonly", "r.grade();", "r: Readonly<Row>"),
                      ts("Pick", "r.grade();", "r: Pick<Row, 'grade'>"),
                      ts("Omit", "r.grade();", "r: Omit<Row, 'near'>"),
                      ts("one in another", "r.grade();", "r: Readonly<Pick<Row, 'grade'>>"),
                      ts("a member's", "s.some.grade?.();", "s: Shelf"),
                      ts("a list of them", "for (const r of rs) r.grade();",
                         "rs: Array<Readonly<Row>>"),
                      ts("a record of them", "r.grade();", "r: Record<string, Row>", "none")));

// The library's name does not decide: what the workspace calls so does.
INSTANTIATE_TEST_SUITE_P(
    OfTheWorkspace, LibraryTypes,
    ::testing::Values(ts("its own Partial", "r.grade();", "r: Partial<Row>", "candidate",
                         "interface Partial<T> { of: T }\n"),
                      EdgeCase{"javascript, by its doc comment",
                               {{"rows.js", "export class Row { grade() {} }\n"},
                                {"use.js",
                                 "import { Row } from './rows';\n/** @param {Promise<Row>} row */\n"
                                 "export function run(row) { row.then((r) => r.grade()); }\n"}},
                               "use.js:run",
                               "rows.js:Row.grade",
                               "certain"}));

} // namespace
