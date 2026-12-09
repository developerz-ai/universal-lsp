// Type diagnostics, only when certain: an argument count a declaration
// cannot take, a member a closed class and its bases lack. Everything the
// engine cannot prove — an untyped receiver, a base from another file, an
// overload, a rest parameter, a Lua call — stays silent.
#include "support.hpp"

#include <gtest/gtest.h>

namespace {

using namespace ulsp::analysis;

std::vector<std::string> diagnostics(std::string_view language, const std::string& text) {
    const auto in = test::infer_text(language, text);
    std::vector<std::string> out;
    for (const auto& d : in.types->diagnostics()) {
        out.push_back(d.code + " " +
                      std::string(text.substr(d.span.begin, d.span.end - d.span.begin)) + ": " +
                      d.message);
    }
    return out;
}

using Lines = std::vector<std::string>;

TEST(TypesDiagnostics, ArityOfFunctionsAndMethods) {
    const std::string text = "class Store {\n"
                             "  put(key: string, value?: number): void {}\n"
                             "  static make(): Store { return new Store(); }\n"
                             "}\n"
                             "function save(s: Store, key: string) {}\n"
                             "const s = new Store();\n"
                             "save(s);\n"
                             "save(s, 'k');\n"
                             "s.put('k', 1, 2);\n"
                             "s.put('k');\n"
                             "Store.make(1);\n";
    EXPECT_EQ(diagnostics("typescript", text),
              (Lines{"type.arity save(s): `save` takes 2 arguments, 1 given",
                     "type.arity s.put('k', 1, 2): `put` takes 1 to 2 arguments, 3 given",
                     "type.arity Store.make(1): `make` takes 0 arguments, 1 given"}));
}

TEST(TypesDiagnostics, AMemberAClosedClassLacks) {
    const std::string text = "class Base { size(): number { return 1; } }\n"
                             "class Store extends Base {\n"
                             "  constructor(private repo: Base) { super(); }\n"
                             "  get count(): number { return 1; }\n"
                             "}\n"
                             "const s = new Store();\n"
                             "s.size();\n"
                             "s.count.toFixed();\n"
                             "s.repo.size();\n"
                             "s.toString();\n"
                             "s.missing();\n";
    EXPECT_EQ(diagnostics("typescript", text),
              (Lines{"type.member s.missing: `Store` has no member `missing`"}));
}

TEST(TypesDiagnostics, NothingUnprovenIsReported) {
    const std::string text = "import { Remote } from './remote';\n"
                             "class Local extends Remote {}\n"
                             "class Indexed { [key: string]: number; }\n"
                             "function rest(...xs: number[]) {}\n"
                             "function fixed(a: number, b: number) {}\n"
                             "function over(a: string): void;\n"
                             "function over(a: string, b: number): void;\n"
                             "function over(a: any, b?: any) {}\n"
                             "declare const anything: any;\n"
                             "new Local().inherited();\n"
                             "new Indexed().whatever;\n"
                             "rest(1, 2, 3);\n"
                             "over('a');\n"
                             "over();\n"
                             "anything.go(1, 2);\n"
                             "const xs = [1];\n"
                             "rest(...xs);\n"
                             "fixed(...xs);\n";
    // `over()`: no overload takes it either, but which signature counts is
    // not one count; `fixed(...xs)`: a spread passes an unknown count.
    EXPECT_EQ(diagnostics("typescript", text), Lines{});
}

TEST(TypesDiagnostics, ABareArrowParameterIsCounted) {
    const std::string text = "const id = x => x;\n"
                             "id(1);\n"
                             "id();\n";
    EXPECT_EQ(diagnostics("typescript", text),
              (Lines{"type.arity id(): `id` takes 1 argument, 0 given"}));
}

TEST(TypesDiagnostics, ComputedNamesAndSettersAreMembers) {
    const std::string text = "const key = 'go';\n"
                             "class E {\n"
                             "  [key]() {}\n"
                             "}\n"
                             "new E().go();\n"
                             "class C {\n"
                             "  ['run']() {}\n"
                             "  'quoted'() {}\n"
                             "  set value(n: number) {}\n"
                             "}\n"
                             "class D {\n"
                             "  [Symbol.iterator]() {}\n"
                             "}\n"
                             "const c = new C();\n"
                             "c.run();\n"
                             "c.quoted();\n"
                             "c.value = 1;\n"
                             "const v = c.value;\n"
                             "new D().anything();\n";
    EXPECT_EQ(diagnostics("typescript", text), Lines{});
}

TEST(TypesDiagnostics, ASharedDiamondOfBasesIsCheckedOnce) {
    // Four levels of ten bases each sharing one ancestor: 10^4 paths per
    // lookup. Positive member lookup and absent-member checks both share
    // visits. Interfaces can be augmented from another file.
    std::string text = "interface L0 { base(): string; }\n";
    for (int i = 1; i <= 4; ++i) {
        std::string bases;
        for (int k = 0; k < 10; ++k) {
            const auto name = "A" + std::to_string(i) + "_" + std::to_string(k);
            text += "interface " + name + " extends L" + std::to_string(i - 1) + " {}\n";
            bases += (k == 0 ? "" : ", ") + name;
        }
        text += "interface L" + std::to_string(i) + " extends " + bases + " {}\n";
    }
    text += "declare const top: L4;\n";
    text += "const inherited = top.base();\n";
    for (int r = 0; r < 50; ++r) {
        text += "top.missing" + std::to_string(r) + ";\n";
    }
    const auto in = test::infer_text("typescript", text);
    EXPECT_FALSE(in.types->exhausted());
    EXPECT_TRUE(in.types->diagnostics().empty());
    EXPECT_EQ(test::type_at(in, text, "inherited ="), "string");
    EXPECT_LT(in.types->steps(), 50'000U);
}

TEST(TypesDiagnostics, PythonArityCountsSelfAndDefaults) {
    const std::string text = "class Repo:\n"
                             "    def find(self, id: str, limit: int = 1) -> None:\n"
                             "        pass\n"
                             "def make(a, b):\n"
                             "    pass\n"
                             "def spread(*args):\n"
                             "    pass\n"
                             "r = Repo()\n"
                             "r.find('a')\n"
                             "r.find()\n"
                             "make(1)\n"
                             "make(1, b=2)\n"
                             "make(*pair)\n"
                             "spread(1, 2, 3)\n"
                             "r.anything()\n";
    EXPECT_EQ(diagnostics("python", text),
              (Lines{"type.arity r.find(): `find` takes 1 to 2 arguments, 0 given",
                     "type.arity make(1): `make` takes 2 arguments, 1 given"}));
}

TEST(TypesDiagnostics, APythonCallIsCheckedAgainstTheNameItsFunctionEndsWith) {
    // `run` calls `f` when it runs, after the module rebound `f`.
    const std::string text = "def f(a):\n"
                             "    pass\n"
                             "def g(a, b):\n"
                             "    pass\n"
                             "def run():\n"
                             "    f(1, 2)\n"
                             "f = g\n";
    EXPECT_EQ(diagnostics("python", text), Lines{});
}

TEST(TypesDiagnostics, AMethodReplacedByAWriteIsNotChecked) {
    const std::string text = "class C:\n"
                             "    def run(self, a):\n"
                             "        pass\n"
                             "def g(a, b):\n"
                             "    pass\n"
                             "c = C()\n"
                             "c.run = g\n"
                             "c.run(1, 2)\n";
    EXPECT_EQ(diagnostics("python", text), Lines{});
}

TEST(TypesDiagnostics, NoneSurviveAnExhaustedBudget) {
    // Find the budget that ends exactly at the check: every smaller one
    // must answer nothing, never a partial list.
    const std::string text = "class C { m(a: number) {} }\n"
                             "function f(a: number) {}\n"
                             "f(1, 2);\n"
                             "new C().m(1, 2);\n";
    const auto full = test::infer_text("typescript", text);
    ASSERT_EQ(full.types->diagnostics().size(), 2U);
    for (std::uint64_t budget = full.types->steps() + 2; budget-- > 0;) {
        SCOPED_TRACE(budget);
        const auto in = test::infer_text("typescript", text, budget);
        const auto n = in.types->diagnostics().size();
        EXPECT_TRUE(in.types->exhausted() ? n == 0 : n == 2);
    }
}

TEST(TypesDiagnostics, LuaIsNeverStrict) {
    const std::string text = "local function f(a) return a end\nf(1, 2, 3)\nf()\n";
    EXPECT_EQ(diagnostics("lua", text), Lines{});
}

TEST(TypesDiagnostics, DecoratorsCanReplaceAFunctionSignature) {
    const std::string text = "def wrap(fn): return lambda a, b: None\n"
                             "@wrap\n"
                             "def wrapped(a): return a\n"
                             "wrapped(1, 2)\n"
                             "def plain(a): return a\n"
                             "plain(1, 2)\n";
    EXPECT_EQ(diagnostics("python", text),
              (Lines{"type.arity plain(1, 2): `plain` takes 1 argument, 2 given"}));
}

TEST(TypesDiagnostics, InterfacesCanGainMembersFromOtherFiles) {
    const std::string text = "interface Item { x: number }\n"
                             "declare const item: Item;\n"
                             "item.y;\n";
    EXPECT_EQ(diagnostics("typescript", text), Lines{});
}

} // namespace
