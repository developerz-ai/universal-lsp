// `deps.load()` where `load` is a field that holds a function: the plugin says that a call may
// go through one (`receivers.callable_fields`), and Tier 3 whose field it is. A method of the
// name comes first, in every language.
#include "edge_cases.hpp"
#include "override_edges.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class CallableFields : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(CallableFields, AreWhatIsCalled) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

const std::string kDeps =
    "export interface Deps { load: (id: string) => number; readonly done?: () => void; "
    "size: number; save(id: string): void }\n"
    "export interface Other { load(id: string): number }\n";

EdgeCase ts(const char* what, const std::string& text, const std::string& to = "deps.ts:Deps.load",
            const std::string& expected = "certain") {
    return {what,
            {{"deps.ts", kDeps}, {"use.ts", "import type { Deps, Other } from './deps';\n" + text}},
            "use.ts:run",
            to,
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    TypeScript, CallableFields,
    ::testing::Values(
        ts("a parameter's", "export function run(d: Deps) { return d.load('x'); }\n"),
        ts("one that may not be there", "export function run(d: Deps) { d.done?.(); }\n",
           "deps.ts:Deps.done"),
        ts("a member's", "export function run(p: { deps: Deps }) { return p.deps.load('x'); }\n"),
        ts("a method beside it", "export function run(d: Deps) { d.save('x'); }\n",
           "deps.ts:Deps.save"),
        ts("no field of another type", "export function run(d: Other) { return d.load('x'); }\n",
           "deps.ts:Deps.load", "none"),
        EdgeCase{"of the class itself",
                 {{"a.ts", "export class Box {\n  handle = (n: number) => n;\n"
                           "  constructor(private readonly done: () => void) {}\n"
                           "  run() { this.done(); return this.handle(1); }\n}\n"}},
                 "a.ts:Box.run",
                 "a.ts:Box.done",
                 "certain"}));

INSTANTIATE_TEST_SUITE_P(
    Languages, CallableFields,
    ::testing::Values(
        EdgeCase{"javascript",
                 {{"a.js",
                   "export class Deps {\n  load = () => 1;\n  run() { return this.load(); }\n}\n"}},
                 "a.js:Deps.run",
                 "a.js:Deps.load",
                 "certain"},
        EdgeCase{
            "go",
            {{"go.mod", "module m\n"},
             {"a.go",
              "package a\n\ntype Deps struct {\n\tLoad func(id string) int\n\tSize int\n}\n"},
             {"b.go", "package a\n\nfunc Run(d Deps) int { return d.Load(\"x\") + d.Size }\n"}},
            "b.go:Run",
            "a.go:Deps.Load",
            "certain"},
        EdgeCase{"python",
                 {{"deps.py", "from typing import Callable\n\nclass Deps:\n    load: "
                              "Callable[[str], int]\n    size: int\n"},
                  {"use.py", "from deps import Deps\n\ndef run(d: Deps) -> int:\n    return "
                             "d.load('x') + d.size\n"}},
                 "use.py:run",
                 "deps.py:Deps.load",
                 "certain"},
        EdgeCase{
            "csharp",
            {{"A.cs", "class Deps { public System.Func<string, int> Load; public int Size; }\n"},
             {"B.cs", "class Use { int Run(Deps d) { return d.Load(\"x\") + d.Size; } }\n"}},
            "B.cs:Use.Run",
            "A.cs:Deps.Load",
            "certain"},
        EdgeCase{"kotlin",
                 {{"A.kt", "class Deps(val load: (String) -> Int, val size: Int)\n"},
                  {"B.kt", "fun run(d: Deps): Int = d.load(\"x\") + d.size\n"}},
                 "B.kt:run",
                 "A.kt:Deps.load",
                 "certain"},
        EdgeCase{"swift",
                 {{"a.swift", "struct Deps { let load: (String) -> Int; let size: Int }\n"},
                  {"b.swift", "func run(d: Deps) -> Int { return d.load(\"x\") + d.size }\n"}},
                 "b.swift:run",
                 "a.swift:Deps.load",
                 "certain"},
        EdgeCase{
            "c",
            {{"a.c",
              "struct ops { int (*get)(int); };\nint run(struct ops *o) { return o->get(1); }\n"}},
            "a.c:run",
            "a.c:ops.get",
            "certain"}));

// What fills the field is one step on: who calls the field may run the method of the literal.
TEST(CallableFields, TheLiteralThatFillsOneIsLinkedToIt) {
    test::expect_overrides(
        {{"a dependency",
          {{"deps.ts", kDeps},
           {"use.ts",
            "import type { Deps } from './deps';\n"
            "export const real: Deps = { load: (id) => id.length, save() {}, size: 1 };\n"}},
          "real.load>Deps.load real.save>Deps.save"}});
}

// A name of the language's own is no type of the workspace, so its members are nobody's here.
TEST(LibraryObjects, AreNoReceiversOfTheWorkspace) {
    const std::string tree = "export class Tree { parse(x: string) {} keys() {} push(x: string) {} "
                             "get(k: string) {} min(n: number) {} }\n";
    const auto found =
        test::edges_of({{"tree.ts", tree},
                        {"use.ts", "export function run(xs: string[], m: Map<string, string>) {\n"
                                   "  JSON.parse('1'); Object.keys({}); Math.min(1, 2);\n"
                                   "  xs.push('a'); m.get('k');\n}\n"}});
    EXPECT_EQ(found.find("use.ts:run -"), std::string::npos) << found;
    const auto own = test::edges_of(
        {{"env.d.ts", "declare global { interface Reader { parse(x: string): void }\n"
                      "  var JSON: Reader }\nexport {};\n"},
         {"use.ts", "export function run() { JSON.parse('1'); }\n"}});
    EXPECT_NE(own.find("use.ts:run -calls"), std::string::npos) << own;
}

} // namespace
