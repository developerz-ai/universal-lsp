// What a call gives is the caller's: `let y = this.make(); y = new Store()` says nothing of `make`,
// nor of what another caller has of it (Solver::give). In TypeScript, JavaScript and Lua; Python's
// are in resolve_python_instances_test.cpp.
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

} // namespace
