// What a call gives is the caller's: `let y = this.make(); y = new Store()` says nothing of `make`,
// nor of what another caller has of it (Solver::give). In TypeScript, JavaScript and Lua; Python's
// are in resolve_python_instances_test.cpp. And what a function gives that returns in several
// places: the one type all of them have, or nothing.
#include "edge_cases.hpp"
#include "override_edges.hpp"

#include <gtest/gtest.h>

#include <string>

namespace {

using namespace ulsp::analysis;
using test::EdgeCase;

const std::string kStores = "class Store { run() {} }\nclass Other { run() {} }\n";

/// `go` of a class `Page` with `members`, which calls the `run` of a Store, or may.
EdgeCase page(const char* what, const std::string& file, const std::string& members,
              const std::string& expected) {
    return {what,
            {{file, kStores + "class Page {\n" + members + "}\n"}},
            file + ":Page.go",
            file + ":Store.run",
            expected};
}

const std::string kNothing = "  make() { throw new Error('one below does'); }\n"
                             "  mix() { let y = this.make(); y = new Store(); return y; }\n"
                             "  go() { this.make().run(); }\n";
const std::string kStore = "  make() { return new Store(); }\n"
                           "  mix() { let y = this.make(); y = new Other(); return y; }\n"
                           "  go() { this.make().run(); }\n";
const std::string kAwaited = "  async make() { return new Store(); }\n"
                             "  async mix() { let y = await this.make(); y = new Other(); }\n"
                             "  async go() { (await this.make()).run(); }\n";

const std::string kLua = "local Store = {}\nStore.__index = Store\nfunction Store:run() end\n"
                         "local Other = {}\nOther.__index = Other\nfunction Other:run() end\n"
                         "local Page = {}\nPage.__index = Page\n";

EdgeCase lua(const char* what, const std::string& text, const std::string& expected) {
    return {what, {{"a.lua", kLua + text}}, "a.lua:Page.go", "a.lua:Store.run", expected};
}

class CallResults : public ::testing::TestWithParam<EdgeCase> {};

TEST_P(CallResults, AreWhatTheFunctionGives) {
    const auto& c = GetParam();
    EXPECT_EQ(test::edge(c), c.expected) << test::edges_of(c.files);
}

INSTANTIATE_TEST_SUITE_P(
    OfOneThatGivesNothing, CallResults,
    ::testing::Values(page("TypeScript", "a.ts", kNothing, "candidate"),
                      page("JavaScript", "a.js", kNothing, "candidate"),
                      lua("Lua",
                          "function Page:make() error('one below does') end\n"
                          "function Page:mix() local y = self:make(); "
                          "y = setmetatable({}, Store); return y end\n"
                          "function Page:go() self:make():run() end\n",
                          "candidate"),
                      page("a field without a type, that nothing writes", "a.ts",
                           "  held;\n  mix() { let y = this.held; y = new Store(); return y; }\n"
                           "  go() { this.held.run(); }\n",
                           "candidate")));

INSTANTIATE_TEST_SUITE_P(
    OfOneThatGivesAStore, CallResults,
    ::testing::Values(
        page("TypeScript", "a.ts", kStore, "certain"),
        page("JavaScript", "a.js", kStore, "certain"),
        page("TypeScript, awaited", "a.ts", kAwaited, "certain"),
        page("JavaScript, awaited", "a.js", kAwaited, "certain"),
        lua("Lua",
            "function Page:make() return setmetatable({}, Store) end\n"
            "function Page:mix() local y = self:make(); y = setmetatable({}, Other); return y end\n"
            "function Page:go() self:make():run() end\n",
            "certain"),
        page("handed to what another object is handed to", "a.js",
             "  take(x) { return x; }\n"
             "  go() { const late = new Store(); this.take(late); this.take(new Other());\n"
             "    late.run(); }\n",
             "certain"),
        page("a field that the constructor writes", "a.ts",
             "  held;\n  constructor() { this.held = new Store(); }\n"
             "  go() { this.held.run(); }\n",
             "certain"),
        EdgeCase{"a parameter that the function gives, and one caller something else too",
                 {{"a.ts", kStores + "function go(store: Store) { store.run(); return store; }\n"
                                     "function mix(x: boolean) { if (x) return new Other(); "
                                     "return go(new Store()); }\n"}},
                 "a.ts:go",
                 "a.ts:Store.run",
                 "certain"}));

/// `go` runs the first of what `make` gives; `mix` has it too, and then `other`.
EdgeCase list(const char* what, const std::string& make, const std::string& other,
              const std::string& go = "this.make()[0].run();",
              const std::string& expected = "certain") {
    return page(what, "a.ts",
                "  make(x) { " + make + " }\n  mix() { let y = this.make(new Store()); y = " +
                    other + "; return y; }\n  go() { " + go + " }\n}\nclass Low extends Store {\n",
                expected);
}

INSTANTIATE_TEST_SUITE_P(
    OfOneThatGivesAList, CallResults,
    ::testing::Values(list("a list, and one caller another too", "return [new Store()];",
                           "[new Other()]"),
                      list("a list of a class below", "return [new Store()];", "[new Low()]"),
                      list("an empty one", "return [new Store()];", "[]"),
                      list("one after the other", "return [new Store()];", "[new Low()]",
                           "for (const each of this.make()) each.run();"),
                      list("a list in a list", "return [[new Store()]];", "[[new Low()]]",
                           "this.make()[0][0].run();"),
                      // What the function says of it holds for every caller.
                      list("of what it is given", "return [x];", "[]",
                           "this.make(new Other())[0].run();", "candidate"),
                      list("of one or another", "return [x ? new Store() : new Other()];", "[]",
                           "this.make(1)[0].run();", "candidate")));

/// `go` in a Page with a Store and a list of them, whose `find` returns `returns`.
EdgeCase several(const char* what, const std::string& file, const std::string& returns,
                 const std::string& go, const std::string& expected = "certain") {
    return page(what, file,
                "  held = new Store();\n  rows = [new Store()];\n  find(x) { " + returns + " }\n" +
                    "  made() { return new Store(); }\n  go() { " + go + " }\n",
                expected);
}

const std::string kNull = "if (x) return null; return this.held;";
const std::string kEmpty = "if (x) return []; return this.rows;";

INSTANTIATE_TEST_SUITE_P(
    LeaveWhatTheyWereReadOf, CallResults,
    ::testing::Values(several("null beside a field", "a.ts", kNull, "this.held.run();"),
                      several("and in JavaScript", "a.js", kNull, "this.held.run();"),
                      several("nothing beside it", "a.ts", "if (x) return; return this.held;",
                              "this.held.run();"),
                      several("another object beside it", "a.ts",
                              "if (x) return new Other(); return this.held;", "this.held.run();"),
                      several("an empty list beside one", "a.ts", kEmpty, "this.rows[0].run();"),
                      several("a list of others beside it", "a.ts",
                              "if (x) return [new Other()]; return this.rows;",
                              "this.rows[0].run();")));

INSTANTIATE_TEST_SUITE_P(
    OfSeveralReturns, CallResults,
    ::testing::Values(
        several("a field, or null", "a.ts", kNull, "this.find(1)?.run();"),
        several("in JavaScript", "a.js", kNull, "this.find(1)?.run();"),
        several("a field, or nothing", "a.ts", "if (x) return; return this.held;",
                "this.find(1)?.run();"),
        several("a list, or an empty one", "a.ts", kEmpty, "this.find(1)[0].run();"),
        several("a list, or null", "a.ts", "if (x) return null; return this.rows;",
                "this.find(1)?.[0].run();"),
        several("two that are made", "a.ts", "if (x) return new Store(); return new Store();",
                "this.find(1).run();"),
        several("one that a method below makes", "a.ts",
                "if (x) return this.made(); return new Store();", "this.find(1).run();"),
        several("what it gives itself", "a.ts",
                "if (x > 3) return this.find(x - 1); return new Store();", "this.find(1).run();"),
        several("what another gives, which gives this one's", "a.ts",
                "if (x) return this.other(x); return new Store(); }\n"
                "  other(x) { if (x) return this.find(x); return new Store();",
                "this.find(1).run();"),
        several("one of its parameters", "a.ts", "if (x) return x; return new Store();",
                "this.find(new Other()).run();", "candidate"),
        several("two objects alike", "a.ts",
                "if (x) return { ok: true, row: new Store() };\n"
                "    return { ok: false, row: new Store() };",
                "this.find(1).row.run();"),
        several("two functions", "a.ts",
                "if (x) return () => new Store(); return () => new Store();",
                "this.find(1)().run();"),
        several("two of two classes", "a.ts", "if (x) return new Other(); return this.held;",
                "this.find(1).run();", "candidate"),
        several("lists of two", "a.ts", "if (x) return [new Other()]; return this.rows;",
                "this.find(1)[0].run();", "candidate")));

TEST(CallResults, OfAClassWithABaseGiveThemselvesToo) {
    const EdgeCase c{
        "what it gives itself, below another class",
        {{"a.ts", kStores + "class Base { size = 1; }\nclass Page extends Base {\n"
                            "  find(x) { if (x) return this.find(x - 1); return this.made(); }\n"
                            "  made() { return new Store(); }\n"
                            "  go() { this.find(1).run(); }\n}\n"}},
        "a.ts:Page.go",
        "a.ts:Store.run",
        "certain"};
    EXPECT_EQ(test::edge(c), c.expected) << test::edges_of(c.files);
}

/// `go` of a module, which calls `make`, a function of any type, for a Store. It is called for an
/// Other as well.
EdgeCase generic(const char* what, const std::string& make, const std::string& store,
                 const std::string& other) {
    return {what,
            {{"a.ts", kStores + make + "function go(all: Store[]) { " + store +
                          " }\nfunction by(all: Other[]) { " + other + " }\n"}},
            "a.ts:go",
            "a.ts:Store.run",
            "certain"};
}

INSTANTIATE_TEST_SUITE_P(
    OfAFunctionOfAnyType, CallResults,
    ::testing::Values(
        generic("one of two",
                "function one<T>(a: T, b: T, x: boolean) { if (x) return a; return b; }\n",
                "one(new Store(), new Store(), true).run();",
                "one(new Other(), new Other(), true).run();"),
        generic("the first, or another",
                "function first<T>(all: T[], b: T) { if (all.length) return all[0]; return b; }\n",
                "first(all, new Store()).run();", "first(all, new Other()).run();"),
        generic("the first, or nothing",
                "function first<T>(all: T[]) { if (!all.length) return undefined; "
                "return all[0]; }\n",
                "first(all)!.run();", "first(all)!.run();")));

} // namespace
