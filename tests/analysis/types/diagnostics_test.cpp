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
                             "function over(a: string): void;\n"
                             "function over(a: string, b: number): void;\n"
                             "function over(a: any, b?: any) {}\n"
                             "declare const anything: any;\n"
                             "new Local().inherited();\n"
                             "new Indexed().whatever;\n"
                             "rest(1, 2, 3);\n"
                             "over('a');\n"
                             "anything.go(1, 2);\n"
                             "const xs = [1];\n"
                             "rest(...xs);\n";
    EXPECT_EQ(diagnostics("typescript", text), Lines{});
}

TEST(TypesDiagnostics, AFileWithASyntaxErrorReportsNothing) {
    const std::string text = "function f(a: number) {}\nf(1, 2);\nconst = ;\n";
    EXPECT_EQ(diagnostics("typescript", text), Lines{});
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
                             "spread(1, 2, 3)\n"
                             "r.anything()\n";
    EXPECT_EQ(diagnostics("python", text),
              (Lines{"type.arity r.find(): `find` takes 1 to 2 arguments, 0 given",
                     "type.arity make(1): `make` takes 2 arguments, 1 given"}));
}

TEST(TypesDiagnostics, LuaIsNeverStrict) {
    const std::string text = "local function f(a) return a end\nf(1, 2, 3)\nf()\n";
    EXPECT_EQ(diagnostics("lua", text), Lines{});
}

} // namespace
