// A getter is read and never called: `c.req.header()` goes through what `get req()` returns,
// whichever file has the class. A method of the name is no such member.
#include "edge_cases.hpp"

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

class Getters : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Getters, AreMembersOfTheirType) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase ts(const char* what, const std::string& member, const std::string& use,
            const std::string& expected = "certain") {
    return {what,
            {{"request.ts", "export class Request { header(name: string) { return name; } }\n"},
             {"context.ts", "import { Request } from './request';\n"
                            "export class Other { header(name: number) { return name; } }\n"
                            "export class Context<E = any> {\n  " +
                                member + "\n}\n"},
             {"use.ts", "import { Context } from './context';\n"
                        "export function run(c: Context) { return " +
                            use + "; }\n"}},
            "use.ts:run",
            "request.ts:Request.header",
            expected};
}

INSTANTIATE_TEST_SUITE_P(
    Languages, Getters,
    ::testing::Values(
        ts("a getter", "get req(): Request { return new Request(); }", "c.req.header('a')"),
        ts("a getter without a written type", "get req() { return new Request(); }",
           "c.req.header('a')"),
        ts("a setter beside it",
           "get req(): Request { return new Request(); }\n  set req(r: Request) {}",
           "c.req.header('a')"),
        ts("one of the class before it",
           "static get req(): Other { return new Other(); }\n"
           "  get req(): Request { return new Request(); }",
           "c.req.header('a')"),
        ts("one of the class after it",
           "get req(): Other { return new Other(); }\n"
           "  static get req(): Request { return new Request(); }",
           "Context.req.header('a')"),
        ts("a method", "req(): Request { return new Request(); }", "c.req.header('a')",
           "candidate"),
        ts("a method that is called", "req(): Request { return new Request(); }",
           "c.req().header('a')"),
        ts("a method called get", "get(): Request { return new Request(); }",
           "c.get().header('a')"),
        EdgeCase{"python",
                 {{"request.py", "class Request:\n    def header(self, name): ...\n"},
                  {"context.py", "from request import Request\n\nclass Context:\n    @property\n"
                                 "    def req(self) -> Request:\n        return Request()\n\n"
                                 "    @req.setter\n    def req(self, r: Request) -> None: ...\n"},
                  {"use.py", "from context import Context\n\ndef run(c: Context):\n"
                             "    return c.req.header('a')\n"}},
                 "use.py:run",
                 "request.py:Request.header",
                 "certain"}));

TEST(GetterSaves, OneThatIsMadeAMethodIsNoMemberElsewhere) {
    const auto context = [](const std::string& word) {
        return "import { Request } from './request';\nexport class Context {\n  " + word +
               "req(): Request { return new Request(); }\n}\n";
    };
    graph::CodeGraph g{parse::LanguageRegistry::builtin()};
    test::load(g, {{"request.ts", "export class Request { header(name: string) {} }\n"},
                   {"context.ts", context("get ")},
                   {"use.ts", "import type { Context } from './context';\n"
                              "export function run(c: Context) { c.req.header('a'); }\n"}});
    const auto goes_through = [&g] {
        return test::reference_edges(g).find("run -calls[resolved]-> request.ts:Request.header") !=
               std::string::npos;
    };
    EXPECT_TRUE(goes_through()) << test::reference_edges(g);
    test::feed(g, "context.ts", context(""));
    g.settle();
    EXPECT_FALSE(goes_through()) << test::reference_edges(g);
}

/// `Real` has accessors of the name that `Item` declares too.
class Accessors : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(Accessors, AreWhatAReadAndAWriteOfThePropertyRun) {
    EXPECT_EQ(test::edge(GetParam()), GetParam().expected) << GetParam().what;
}

EdgeCase used(const char* what, const std::string& members, const std::string& to,
              const std::string& expected = "certain", const std::string& use = "r.flag = true") {
    return {what,
            {{"item.ts", "export interface Item { flag: boolean }\n"},
             {"real.ts", "import { Item } from './item';\nexport class Real implements Item {\n  " +
                             members + "\n}\n"},
             {"use.ts", "import { Real } from './real';\n"
                        "export function run() { const r = new Real(); " +
                            use + "; }\n"}},
            "use.ts:run",
            to,
            expected};
}

const std::string kBoth = "get flag() { return true; }\n  set flag(v: boolean) {}";
const std::string kPython = "class Item:\n    flag = False\n\nclass Real(Item):\n    @property\n"
                            "    def flag(self): ...\n    @flag.setter\n"
                            "    def flag(self, v): ...\n\ndef run():\n    r = Real()\n"
                            "    r.flag = True\n";

INSTANTIATE_TEST_SUITE_P(
    Languages, Accessors,
    ::testing::Values(
        used("written: not the getter beside it", kBoth, "real.ts:Real.flag"),
        used("nor what the interface says", kBoth, "item.ts:Item.flag", "none"),
        used("read", kBoth, "real.ts:Real.flag", "certain", "return r.flag"),
        used("read, and not the interface's", kBoth, "item.ts:Item.flag", "none", "return r.flag"),
        used("one alone", "set flag(v: boolean) {}", "real.ts:Real.flag"),
        used("a field", "flag = false;", "real.ts:Real.flag"),
        used("nothing of its own", "other = 1;", "item.ts:Item.flag"),
        EdgeCase{"python", {{"a.py", kPython}}, "a.py:run", "a.py:Item.flag", "none"},
        EdgeCase{"python's own", {{"a.py", kPython}}, "a.py:run", "a.py:Real.flag", "certain"}));

} // namespace
