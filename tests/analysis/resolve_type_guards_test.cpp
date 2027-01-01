// A function that says what its argument is, `isOpen(desk): desk is OpenDesk`, or a method what its
// object is, `hasTill(): this is OpenDesk`. Behind a call of one, and behind `desk instanceof
// OpenDesk`, a Desk may be an OpenDesk: where that declares a member again nothing here says which
// of the two is meant.
#include "edge_cases.hpp"
#include "one_save.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;
using test::Save;

const std::string kDesk =
    "export interface Desk {\n  hasTill(): this is OpenDesk;\n  isWide(): boolean;\n"
    "  till(): number;\n  shut(): void;\n  size: number;\n}\n"
    "export interface OpenDesk extends Desk { till(): 1; size: 2 }\n"
    "export interface Lamp { till(): number }\n"
    "export function isOpen(d: Desk): d is OpenDesk { return d.size > 1; }\n"
    "export const isWide = (d: Desk): d is OpenDesk & { wide: true } => d.size > 2;\n"
    "export function assertOpen(d: Desk): asserts d is OpenDesk {}\n"
    "export function isLamp(d: unknown): d is Lamp { return true; }\n";

class TypeGuards : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(TypeGuards, LeaveWhatTheyMayChangeAGuess) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase use(const char* what, const std::string& body, const std::string& to,
             const std::string& expected) {
    return {what,
            {{"desk.ts", kDesk},
             {"use.ts", "import { Desk, isOpen, isWide, assertOpen, isLamp } from './desk';\n"
                        "export function run(desk: Desk, other: Desk) { " +
                            body +
                            " }\nexport function apart(desk: Desk) { return desk.hasTill(); }\n"}},
            "use.ts:run",
            "desk.ts:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    BehindOne, TypeGuards,
    ::testing::Values(
        use("a method, after an early return", "if (!desk.hasTill()) { return; } desk.till();",
            "Desk.till", "candidate"),
        use("which may be the other one's", "if (!desk.hasTill()) { return; } desk.till();",
            "OpenDesk.till", "candidate"),
        use("in the branch", "if (desk.hasTill()) { desk.till(); }", "OpenDesk.till", "candidate"),
        use("in the condition", "return desk.hasTill() && desk.till();", "OpenDesk.till",
            "candidate"),
        use("a field", "if (desk.hasTill()) { return desk.size; }", "OpenDesk.size", "candidate"),
        use("a function that asks", "if (isOpen(desk)) { desk.till(); }", "OpenDesk.till",
            "candidate"),
        use("a constant that holds one", "if (isWide(desk)) { desk.till(); }", "OpenDesk.till",
            "candidate"),
        use("one that throws", "assertOpen(desk); desk.till();", "OpenDesk.till", "candidate"),
        use("one that may not be there", "if (desk.hasTill?.()) { desk.till(); }", "OpenDesk.till",
            "candidate"),
        use("beside a block with a variable of its name",
            "if (desk.hasTill()) { { const desk: Desk = other; } desk.till(); }", "OpenDesk.till",
            "candidate"),
        use("in a callback after it",
            "if (!desk.hasTill()) { return; } [1].map(() => desk.till());", "OpenDesk.till",
            "candidate")));

/// The same of classes, which `instanceof` tells apart.
EdgeCase checked(const char* what, const std::string& body, const std::string& to,
                 const std::string& expected) {
    return {what,
            {{"desk.ts", "export class Desk { till() { return 1; } shut() {} static make() {} }\n"
                         "export class OpenDesk extends Desk { till() { return 2; }\n"
                         "  static make() {} }\n"
                         "export interface WideDesk extends Desk { till(): 3 }\n"
                         "export declare const WideDesk: { new (): WideDesk };\n"},
             {"use.ts", "import { Desk, OpenDesk, WideDesk } from './desk';\n"
                        "import * as desks from './desk';\n"
                        "export function run(desk: Desk) { " +
                            body + " }\n"}},
            "use.ts:run",
            "desk.ts:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    BehindInstanceof, TypeGuards,
    ::testing::Values(
        checked("in the branch", "if (desk instanceof OpenDesk) { desk.till(); }", "OpenDesk.till",
                "candidate"),
        checked("after an early return", "if (!(desk instanceof OpenDesk)) return; desk.till();",
                "Desk.till", "candidate"),
        checked("a class of a module", "return desk instanceof desks.OpenDesk && desk.till();",
                "OpenDesk.till", "candidate"),
        checked("a class in parentheses", "if (desk instanceof (OpenDesk)) { desk.till(); }",
                "OpenDesk.till", "candidate"),
        checked("one of a module there",
                "if (desk instanceof ((/* wide */ desks.OpenDesk))) { desk.till(); }",
                "OpenDesk.till", "candidate"),
        checked("an interface beside a constant", "if (desk instanceof WideDesk) { desk.till(); }",
                "WideDesk.till", "candidate"),
        checked("a member that is not declared again",
                "if (desk instanceof OpenDesk) { desk.shut(); }", "Desk.shut", "certain"),
        checked("one of the class itself", "if (desk instanceof OpenDesk) { Desk.make(); }",
                "Desk.make", "certain"),
        checked("a call before it", "desk.till(); return desk instanceof OpenDesk;", "Desk.till",
                "certain"),
        checked("a member of an object that is made there",
                "if (desk instanceof OpenDesk) { const other: Desk = { till: 1 }; }", "Desk.till",
                "certain"),
        checked("a callback before it, which has no name", // a known limit
                "[desk].some(each => each instanceof OpenDesk); desk.till();", "Desk.till",
                "candidate"),
        checked("a member that is taken out of it",
                "if (desk instanceof OpenDesk) { const { till } = desk; }", "Desk.till",
                "candidate"),
        checked("a class that is only read", "[OpenDesk]; desk.till();", "Desk.till", "certain")));

INSTANTIATE_TEST_SUITE_P(
    NotTouched, TypeGuards,
    ::testing::Values(
        use("a call before it", "desk.till(); if (!desk.hasTill()) { return; }", "Desk.till",
            "certain"),
        use("the guard", "if (!desk.hasTill()) { return; }", "Desk.hasTill", "certain"),
        use("a member that the other has not again", "if (desk.hasTill()) { desk.shut(); }",
            "Desk.shut", "certain"),
        use("another object", "if (desk.hasTill()) { other.till(); }", "Desk.till", "certain"),
        use("another variable of its name",
            "if (desk.hasTill()) { const desk: Desk = other; desk.till(); }", "Desk.till",
            "certain"),
        use("the one around that", "{ const desk: Desk = other; desk.hasTill(); } desk.till();",
            "Desk.till", "certain"),
        use("a method that says nothing", "if (desk.isWide()) { desk.till(); }", "Desk.till",
            "certain"),
        use("a guard that is only read", "const check = desk.hasTill; desk.till();", "Desk.till",
            "certain"),
        use("a function of one that is", "const check = isOpen; desk.till();", "Desk.till",
            "certain"),
        use("a type that is no Desk", "if (isLamp(other)) { desk.till(); }", "Desk.till",
            "certain"),
        use("another function's", "desk.till();", "Desk.till", "certain")));

class TypeGuardSaves : public ::testing::TestWithParam<Save> {};

TEST_P(TypeGuardSaves, LeaveWhatAFreshGraphSays) {
    test::leaves_what_a_fresh_graph_says(GetParam(), test::Start::extracted);
}

std::string changed(std::string text, std::string_view was, std::string_view now) {
    return text.replace(text.find(was), was.size(), now);
}

/// `check` stands in front of a use of `till`.
Save save(std::string name, const std::string& check, const std::string& text) {
    return {.name = std::move(name),
            .before = {{"desk.ts", kDesk},
                       {"use.ts", "import { Desk, isOpen } from './desk';\n"
                                  "export function run(desk: Desk) {\n  if (!" +
                                      check + ") { return; }\n  desk.till();\n}\n"}},
            .written = {{"desk.ts", text}}};
}

INSTANTIATE_TEST_SUITE_P(OfTheGuard, TypeGuardSaves,
                         ::testing::Values(save("ItSaysNothingMore", "desk.hasTill()",
                                                changed(kDesk, "this is OpenDesk", "boolean")),
                                           save("ItSaysAnother", "desk.hasTill()",
                                                changed(kDesk, "this is OpenDesk", "this is Lamp")),
                                           save("TheMemberIsNotDeclaredAgain", "desk.hasTill()",
                                                changed(kDesk, "till(): 1; size: 2", "size: 2")),
                                           save("TheTypeIsBuiltOnNoDesk", "isOpen(desk)",
                                                changed(kDesk, "OpenDesk extends Desk",
                                                        "OpenDesk"))),
                         [](const auto& each) { return each.param.name; });

} // namespace
