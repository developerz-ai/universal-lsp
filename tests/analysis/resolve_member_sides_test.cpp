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
        door("in a static block", "  static { this.shut(); }\n", "", "Door", "Till.shut",
             "candidate"),
        door("in a member without a name", "  [Symbol.iterator]() { return this.open(); }\n", "",
             "Door", "Till.open", "candidate"),
        door("in one, of what one side has",
             "  #kept = 1;\n  *[Symbol.iterator]() { yield "
             "this.#kept; }\n",
             "", "Door", "Door.#kept"),
        door("in a static block, of what one side has",
             "  static kept = 1;\n  static { "
             "this.kept; }\n",
             "", "Door", "Door.kept"),
        door("in one, of what an interface has too", "",
             "interface Shut { lock(): void }\nclass Gate implements Shut {\n  lock() {}\n"
             "  [Symbol.dispose]() { this.lock(); }\n}\n",
             "Gate", "Gate.lock"),
        door("super in a member without a name", "",
             "class Gate extends Till { [Symbol.iterator]() { return super.open(); } }\n", "Gate",
             "Till.open"),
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

/// Till has a `make` and a `wrap` on each side, with nothing between the two: no signatures of one
/// function. What `wrap` gives this file alone tells, for another it is a T.
EdgeCase beside(const char* what, const std::string& body, const std::string& to,
                const std::string& expected = "certain") {
    return {what,
            {{"a.ts", "class Row { run() {} }\nclass Desk { run() {} }\nclass Till {\n"
                      "  static wrap<T>(at: T): T[] { return [at]; }\n"
                      "  wrap<T>(at: T): T { return at; }\n"
                      "  static make(): Row { return new Row(); }\n"
                      "  make(): Desk { return new Desk(); }\n"
                      "  static find(at: string): Row;\n  static find(at: number): Desk;\n"
                      "  static find(at: any): any { return at; }\n"
                      "  find(at: string): Desk { return new Desk(); }\n}\n"
                      "function go(till: Till) { " +
                          body + " }\n"}},
            "a.ts:go",
            "a.ts:" + to + ".run",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    WithTheOtherSideBesideIt, MemberSides,
    ::testing::Values(beside("an object's", "till.wrap(new Desk()).run();", "Desk"),
                      beside("and not the other class", "till.wrap(new Desk()).run();", "Row",
                             "none"),
                      beside("the class's", "Till.wrap(new Row())[0].run();", "Row"),
                      beside("what each says it gives", "till.make().run();", "Desk"),
                      beside("what each says it gives, of the class", "Till.make().run();", "Row"),
                      beside("beside several of the class", "till.find('a').run();", "Desk"),
                      beside("one of several of the class", "Till.find('a').run();", "Row"),
                      beside("another of them", "Till.find(1).run();", "Desk")));

/// What a class or an interface says of its methods without a body: `static` is of the class, but
/// where the method is called so.
EdgeCase declared(const char* what, const std::string& body, const std::string& to) {
    return {what,
            {{"a.ts", "class Row { run() {} }\nclass Desk { run() {} }\ndeclare class Till {\n"
                      "  static make(): Row;\n  static wrap<T>(at: T): T;\n"
                      "  wrap<T>(at: T): T[];\n}\n"
                      "class Files { static<T>(at: T): T { return at; } }\n"
                      "interface Kit { static<T>(at: T): T }\n"
                      "function go(till: Till, files: Files, kit: Kit) { " +
                          body + " }\n"}},
            "a.ts:go",
            "a.ts:" + to + ".run",
            "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    WithoutABody, MemberSides,
    ::testing::Values(
        declared("the class's", "Till.make().run();", "Row"),
        declared("the class's, beside an object's", "Till.wrap(new Desk()).run();", "Desk"),
        declared("an object's, beside the class's", "till.wrap(new Desk())[0].run();", "Desk"),
        declared("a method that is called `static`", "files.static(new Desk()).run();", "Desk"),
        declared("a signature that is", "kit.static(new Desk()).run();", "Desk")));

/// Gate has an `open` of its instances alone and Yard, which extends it, a `shut` of its own alone:
/// where the side that is asked for has none, the other one's may be meant.
EdgeCase alone(const char* what, const std::string& inside, const std::string& below,
               const std::string& from, const std::string& to,
               const std::string& expected = "candidate") {
    return {what,
            {{"a.js", "export class Gate {\n  open() { return 1; }\n}\n"
                      "export class Yard extends Gate {\n  static shut() { return 1; }\n" +
                          inside + "}\n" + below},
             {"b.js", "import { Yard } from './a';\nimport * as kit from './a';\n"
                      "export function named() { return Yard.open(); }\n"
                      "export function through() { return kit.Yard.open(); }\n"
                      "export function made() { return new Yard().shut(); }\n"}},
            from,
            "a.js:" + to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    OfOneSideAlone, MemberSides,
    ::testing::Values(
        alone("the class by its name", "", "export function go() { return Yard.open(); }\n",
              "a.js:go", "Gate.open"),
        alone("made", "", "export function go() { return new Yard().shut(); }\n", "a.js:go",
              "Yard.shut"),
        alone("in a method", "  go() { return this.shut(); }\n", "", "a.js:Yard.go", "Yard.shut"),
        alone("in a static method", "  static go() { return this.open(); }\n", "", "a.js:Yard.go",
              "Gate.open"),
        alone("super in a static method", "  static go() { return super.open(); }\n", "",
              "a.js:Yard.go", "Gate.open"),
        alone("an imported class", "", "", "b.js:named", "Gate.open"),
        alone("a class of a module", "", "", "b.js:through", "Gate.open"),
        alone("made of an imported class", "", "", "b.js:made", "Yard.shut"),
        alone("the nearest one", "  open() { return 2; }\n", "", "b.js:named", "Yard.open"),
        alone("not the one that it hides", "  open() { return 2; }\n", "", "b.js:named",
              "Gate.open", "none"),
        alone("not where the class has one", "  static open() { return 2; }\n", "", "b.js:named",
              "Gate.open", "none"),
        alone("which is the one", "  static open() { return 2; }\n", "", "b.js:named", "Yard.open",
              "certain")));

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
