// What `fun held() = kit(1)` gives is the type of the `kit` that `held` sees. Where the value is
// read the name may be another function's, of the class or the function around: that one says
// nothing. The same of what a function takes, which says whose an object is that it is called with.
#include "edge_cases.hpp"

#include <map>
#include <ostream>
#include <string>

namespace {

using ulsp::analysis::test::EdgeCase;
using Files = std::map<std::string, std::string>;

const std::string kTypes = "class Kit { fun read() = 1 }\nclass Kot { fun read() = 1 }\n";
const std::string kSeveral = "class Use {\n  fun kit(a: Int): Kit = Kit()\n"
                             "  fun kit(a: String): Kit = Kit()\n  fun held() = kit(1)\n"
                             "  fun own(u: Use) { u.held().read() }\n}\n";
const std::string kAsk =
    "class Ask {\n  fun kit(): Kot = Kot()\n  fun go(u: Use) { u.held().read() }\n}\n";
const std::string kCompanions = "class Use {\n  companion object { fun kit(): Kit = Kit() }\n"
                                "  class In {\n    companion object { fun kit(): Kot = Kot() }\n"
                                "    fun own() { val k = kit(); k.read() }\n  }\n"
                                "  fun held() = kit()\n"
                                "  fun own() { val k = kit(); k.read() }\n}\n";

EdgeCase kotlin(const char* what, const std::string& use, const std::string& from,
                const std::string& to, const char* expected) {
    return {what, {{"use.kt", kTypes + use}}, "use.kt:" + from, "use.kt:" + to, expected};
}

const Files kImported{
    {"kits.kt", "package kits\n" + kTypes + "fun kit(a: Int): Kit = Kit()\n"},
    {"use.kt",
     "package use\nimport kits.kit\nimport kits.Kot\nclass Use { fun held() = kit(1) }\n" + kAsk}};
const Files kSwift{{"Package.swift", "let package = Package(name: \"Shop\")\n"},
                   {"Sources/Shop/kits.swift", "class Kit { func read() -> Int { return 1 } }\n"
                                               "class Kot { func read() -> Int { return 1 } }\n"
                                               "func kit(_ a: Int) -> Kit { return Kit() }\n"},
                   {"Sources/Shop/use.swift", "class Use { let held = kit(1) }\nclass Ask {\n"
                                              "  func kit() -> Kot { return Kot() }\n"
                                              "  func go(u: Use) { u.held.read() }\n}\n"}};
const Files kPython{{"kits.py", "class Kit:\n    def read(self): return 1\n\n"
                                "class Kot:\n    def read(self): return 1\n\n"
                                "def kit(a) -> Kit: return Kit()\n"},
                    {"use.py", "from kits import kit, Kot\n\nclass Use:\n"
                               "    def held(self): return kit(1)\n\n"
                               "def go(u: Use):\n    def kit() -> Kot: return Kot()\n    kit()\n"
                               "    u.held().read()\n\n"
                               "def other(u: Use):\n    u.held().read()\n"}};

class WhoseFunction : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(WhoseFunction, IsTheOneThatWasCalled) {
    EXPECT_EQ(ulsp::analysis::test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

INSTANTIATE_TEST_SUITE_P(
    InEach, WhoseFunction,
    ::testing::Values(
        kotlin("Kotlin, several of a class, in one with its own", kSeveral + kAsk, "Ask.go",
               "Kot.read", "candidate"),
        kotlin("Kotlin, several of a class, in that class", kSeveral + kAsk, "Use.own", "Kit.read",
               "certain"),
        EdgeCase{"Kotlin, another file's, in a class with its own", kImported, "use.kt:Ask.go",
                 "kits.kt:Kot.read", "candidate"},
        kotlin("Kotlin, a companion's, in a class with its own", kCompanions + kAsk, "Ask.go",
               "Kot.read", "candidate"),
        kotlin("Kotlin, a companion's, in its class", kCompanions, "Use.own", "Kit.read",
               "certain"),
        kotlin("Kotlin, that of a class in it", kCompanions, "Use.In.own", "Kot.read", "certain"),
        EdgeCase{"Swift, another file's, in a class with its own", kSwift,
                 "Sources/Shop/use.swift:Ask.go", "Sources/Shop/kits.swift:Kot.read", "candidate"},
        EdgeCase{"Python, another file's, in a function with its own", kPython, "use.py:go",
                 "kits.py:Kot.read", "candidate"},
        EdgeCase{"Python, in one without", kPython, "use.py:other", "kits.py:Kit.read",
                 "certain"}));

const std::string kTour = "{ now: { label: 'x', id: 1 }, names: [] }";

EdgeCase script(const char* what, const std::string& use, const std::string& from,
                const std::string& to, const char* expected) {
    return {what,
            {{"tour.ts", "export interface Stop { label: string; id: number }\n"
                         "export interface Lamp { label: string; id: number; lit: boolean }\n"
                         "export interface Tour { now: Stop; names: string[] }\n"},
             {"use.ts", "import { Lamp, Stop, Tour } from './tour';\n" + use}},
            "use.ts:" + from,
            "tour.ts:" + to,
            expected};
}

EdgeCase in_run(const char* what, const std::string& body, const std::string& to) {
    return script(what, "export function run() { " + body + " }\n", "run", to, "certain");
}

/// A function in a function, which is called there.
INSTANTIATE_TEST_SUITE_P(
    OfALocalFunction, WhoseFunction,
    ::testing::Values(
        in_run("a constant", "const go = (t: Tour) => t; go(" + kTour + ");", "Tour.names"),
        in_run("an object in the object", "const go = (t: Tour) => t; go(" + kTour + ");",
               "Stop.label"),
        in_run("some of a type", "const go = (t: Partial<Tour>) => t; go({ names: [] });",
               "Tour.names"),
        in_run("a function expression", "const go = function (s: Stop) {}; go({ id: 1 });",
               "Stop.id"),
        in_run("one that is declared below the call", "go({ id: 1 }); function go(s: Stop) {}",
               "Stop.id"),
        in_run("what it calls a function with",
               "const go = (on: (s: Stop) => void) => {}; go(s => s.id);", "Stop.id"),
        in_run("one that several calls tell apart",
               "const go = (at: string, s: Stop) => {}; go('a', { id: 1 }); go('b', { id: 2 });",
               "Stop.id"),
        script("in a method",
               "class Box { run() { const go = (s: Stop) => {}; go({ id: 1 }); } }\n", "Box.run",
               "Stop.id", "certain"),
        script("in a function beside it",
               "function run() {\n  const go = (s: Stop) => {};\n"
               "  const again = () => go({ id: 1 });\n}\n",
               "run.again", "Stop.id", "certain"),
        in_run("one of the name in a callback",
               "const go = (s: Stop) => {}; [1].forEach(() => { const go = new Map(); go.get(1); "
               "}); go({ id: 1 });",
               "Stop.id"),
        script("the file's, beside one in a branch",
               "function go(s: Stop) {}\nfunction run(far: boolean) {\n"
               "  if (far) { const go = (l: Lamp) => {}; go({ lit: true }); }\n"
               "  go({ id: 1 });\n}\n",
               "run", "Stop.id", "certain"),
        in_run("in one callback, with another in the next",
               "[1].map(() => { const go = (s: Stop) => {}; go({ id: 1 }); });"
               " [1].map(() => { const go = (l: Lamp) => {}; go({ lit: true }); });",
               "Stop.id")));

/// `{ draw: ... }` in an object is no function that `draw()` calls.
INSTANTIATE_TEST_SUITE_P(
    BesideAKeyOfItsName, WhoseFunction,
    ::testing::Values(script("in the function under the key",
                             "function draw(n: string, s: Stop) {}\n"
                             "export const all = { draw: (n: string) => draw(n, { id: 1 }) };\n",
                             "all.draw", "Stop.id", "certain"),
                      script("in a method",
                             "function draw(n: string, s: Stop) {}\n"
                             "export const all = { draw(n: string) { draw(n, { id: 1 }); } };\n",
                             "all.draw", "Stop.id", "certain"),
                      in_run("in a function that has the object",
                             "const draw = (s: Stop) => {}; draw({ id: 1 });"
                             " return { draw: () => {} };",
                             "Stop.id")));

/// What `go` hands over is read where `go` is another function.
INSTANTIATE_TEST_SUITE_P(
    WhereAnotherHasTheName, WhoseFunction,
    ::testing::Values(
        script("in a function",
               "export function run() {\n  const go = (on: (s: Stop) => void) => {};\n"
               "  go(s => {\n    const deep = () => {\n"
               "      const go = (on: (l: Lamp) => void) => {};\n      return s.id;\n    };\n"
               "  });\n}\n",
               "run.deep", "Lamp.id", "candidate"),
        script("in a callback",
               "export function run() {\n  const go = (on: (s: Stop) => void) => {};\n"
               "  go(s => {\n    const go = (on: (l: Lamp) => void) => {};\n    s.id;\n  });\n}\n",
               "run", "Lamp.id", "candidate")));

} // namespace
