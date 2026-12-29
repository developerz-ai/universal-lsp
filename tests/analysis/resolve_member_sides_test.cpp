// TypeScript, JavaScript: a class has the members of its instances and those of its own, and may
// have one of a name on each side. `static open()` hides no `open()` that an instance inherits.
#include "edge_cases.hpp"

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class MemberSides : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(MemberSides, AreApart) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

/// Till has an `open` of its instances and a `shut` of its own, and Door, which extends it, the
/// two the other way round: what `from` leads to, with `inside` in Door and `below` after it.
EdgeCase door(const char* what, const std::string& inside, const std::string& below,
              const std::string& from, const std::string& to,
              const std::string& expected = "certain") {
    return {what,
            {{"a.ts", "export class Till {\n  open() { return 1; }\n  static shut() { return 1; }\n"
                      "}\nexport class Door extends Till {\n  static open() { return 'x'; }\n"
                      "  shut() { return 'x'; }\n" +
                          inside + "}\n" + below}},
            "a.ts:" + from,
            "a.ts:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfThis, MemberSides,
    ::testing::Values(
        door("in a method", "  go() { return this.open(); }\n", "", "Door.go", "Till.open"),
        door("in a method, none of the class", "  go() { return this.open(); }\n", "", "Door.go",
             "Door.open", "none"),
        door("in a static method", "  static go() { return this.shut(); }\n", "", "Door.go",
             "Till.shut"),
        door("in a static method, none of an instance", "  static go() { return this.shut(); }\n",
             "", "Door.go", "Door.shut", "none"),
        door("the class's own in a static method", "  static go() { return this.open(); }\n", "",
             "Door.go", "Door.open"),
        door("in a callback of a method", "  go() { return [1].map(() => this.open()); }\n", "",
             "Door.go", "Till.open"),
        door("in a field", "  size = this.open();\n", "", "Door.size", "Till.open"),
        door("in a static field", "  static size = this.shut();\n", "", "Door.size", "Till.shut"),
        door("in a static block", "  static { this.shut(); }\n", "", "Door", "Till.shut"),
        door("super in a method", "  go() { return super.open(); }\n", "", "Door.go", "Till.open"),
        door("super past a class that has it for itself", "",
             "class Gate extends Door { go() { return super.open(); } }\n", "Gate.go", "Till.open"),
        door("super in a static method", "",
             "class Gate extends Door { static go() { return super.shut(); } }\n", "Gate.go",
             "Till.shut")));

INSTANTIATE_TEST_SUITE_P(
    OfAValue, MemberSides,
    ::testing::Values(
        door("of a type", "", "export function go(d: Door) { return d.open(); }\n", "go",
             "Till.open"),
        door("of a type, none of the class", "",
             "export function go(d: Door) { return d.open(); }\n", "go", "Door.open", "none"),
        door("made", "", "export function go() { return new Door().open(); }\n", "go", "Till.open"),
        door("kept", "", "export function go() { const d = new Door(); return d.open(); }\n", "go",
             "Till.open"),
        door("the class by its name", "", "export function go() { return Door.shut(); }\n", "go",
             "Till.shut"),
        door("the class by its name, none of an instance", "",
             "export function go() { return Door.shut(); }\n", "go", "Door.shut", "none"),
        door("the class's own", "", "export function go() { return Door.open(); }\n", "go",
             "Door.open")));

INSTANTIATE_TEST_SUITE_P(
    Others, MemberSides,
    ::testing::Values(
        EdgeCase{"a field",
                 {{"a.ts", "class Till { open = 1; }\nclass Door extends Till {\n"
                           "  static open = 'x';\n  go() { return this.open; }\n}\n"}},
                 "a.ts:Door.go",
                 "a.ts:Till.open",
                 "certain"},
        EdgeCase{"both in one class",
                 {{"a.ts", "class Door {\n  static open() {}\n  open() {}\n"
                           "  go() { return this.open(); }\n}\n"}},
                 "a.ts:Door.go",
                 "a.ts:Door.open",
                 "certain"},
        EdgeCase{"both in one class, by its name",
                 {{"a.ts", "class Door {\n  open() {}\n  static open() {}\n}\n"
                           "function go() { return Door.open(); }\n"}},
                 "a.ts:go",
                 "a.ts:Door.open",
                 "certain"},
        EdgeCase{"in three files",
                 {{"a.ts", "export class Till { open() {} }\n"},
                  {"b.ts", "import { Till } from './a';\n"
                           "export class Door extends Till { static open() {} }\n"},
                  {"c.ts", "import { Door } from './b';\n"
                           "export function go(d: Door) { return d.open(); }\n"}},
                 "c.ts:go",
                 "a.ts:Till.open",
                 "certain"},
        EdgeCase{"in three files, by the class's name",
                 {{"a.ts", "export class Till { static open() {} }\n"},
                  {"b.ts", "import { Till } from './a';\n"
                           "export class Door extends Till { open() {} }\n"},
                  {"c.ts", "import * as kit from './b';\n"
                           "export function go() { return kit.Door.open(); }\n"}},
                 "c.ts:go",
                 "a.ts:Till.open",
                 "certain"},
        EdgeCase{"in three files, of a type by the module",
                 {{"a.ts", "export class Till { open() {} }\n"},
                  {"b.ts", "import { Till } from './a';\n"
                           "export class Door extends Till { static open() {} }\n"},
                  {"c.ts", "import * as kit from './b';\n"
                           "export function go(d: kit.Door) { return d.open(); }\n"}},
                 "c.ts:go",
                 "a.ts:Till.open",
                 "certain"},
        EdgeCase{"in three files, a field of the class by its name",
                 {{"a.ts", "export class Till { static open = () => 1; }\n"},
                  {"b.ts", "import { Till } from './a';\n"
                           "export class Door extends Till { open = () => 2; }\n"},
                  {"c.ts", "import * as kit from './b';\n"
                           "export function go() { return kit.Door.open(); }\n"}},
                 "c.ts:go",
                 "a.ts:Till.open",
                 "certain"},
        // What the library's class has is not told: a guess, and no proof of the static one.
        EdgeCase{"of a library's class",
                 {{"a.ts", "import { Till } from 'lib';\nclass Door extends Till {\n"
                           "  static open() {}\n  go() { return this.open(); }\n}\n"}},
                 "a.ts:Door.go",
                 "a.ts:Door.open",
                 "candidate"},
        EdgeCase{"javascript",
                 {{"a.js", "class Till { open() { return 1; } }\nclass Door extends Till {\n"
                           "  static open() { return 'x'; }\n  go() { return this.open(); }\n}\n"}},
                 "a.js:Door.go",
                 "a.js:Till.open",
                 "certain"},
        EdgeCase{"a namespace beside the class",
                 {{"a.ts", "class Door { shut() {} }\n"
                           "namespace Door { export function open() {} }\n"
                           "function go() { return Door.open(); }\n"}},
                 "a.ts:go",
                 "a.ts:Door.open",
                 "certain"}));

} // namespace
