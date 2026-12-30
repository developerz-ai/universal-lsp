// A rename of what a file hands out by its own name: `module.exports = { price }` was written
// `{ price: fee }` while each importer got `m.fee()`, a preview without a word of it. Both ends
// have one name after it, whichever of them moves (engine/src/index/handed_out.cpp).
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <ostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using ulsp::test::slurp;
using ulsp::test::spit;

using Texts = std::vector<std::pair<std::string, std::string>>;

struct HandOut {
    std::string test;
    Texts before;
    Texts after; // of those that change
    /// The members of the call beside the symbol and its new name.
    std::string more{};
};

void PrintTo(const HandOut& c, std::ostream* out) {
    *out << c.test;
}

class EngineMcpHandedOutRename : public ulsp::test::McpFixture,
                                 public testing::WithParamInterface<HandOut> {
protected:
    ulsp::test::ToolCall rename(const std::string& more = {}) {
        const auto& c = GetParam();
        for (const auto& [path, text] : c.before) {
            spit(repo() / path, text);
        }
        start();
        return call("rename", R"({"handle":")" + c.before.front().first +
                                  R"(:price","new_name":"fee","apply":true)" + more + "}");
    }

    void expect_texts(const Texts& changed, const std::string& answer) {
        for (const auto& [path, text] : GetParam().before) {
            const auto now = std::ranges::find(changed, path, &Texts::value_type::first);
            EXPECT_EQ(slurp(repo() / path), now == changed.end() ? text : now->second)
                << path << "\n"
                << answer;
        }
    }
};

class HandedOutByItsName : public EngineMcpHandedOutRename {};

TEST_P(HandedOutByItsName, HasOneNameAtBothEnds) {
    const auto r = rename(GetParam().more);
    EXPECT_TRUE(r.text.starts_with("status: applied\n")) << r.text;
    expect_texts(GetParam().after, r.text);
}

/// Refused, and nothing written: the uses are not proven to be of it.
class HandedOutSomehow : public EngineMcpHandedOutRename {};

TEST_P(HandedOutSomehow, IsNotProvenOfWhoTakesIt) {
    const auto r = rename();
    EXPECT_TRUE(r.text.starts_with("status: refused\n")) << r.text;
    EXPECT_NE(r.text.find("not proven to mean this symbol"), std::string::npos) << r.text;
    EXPECT_NE(r.text.find("src/b.js:2"), std::string::npos) << r.text;
    expect_texts({}, r.text);
}

const std::string kPrice = "function price(n) {\n  return n;\n}\n";
const std::string kFee = "function fee(n) {\n  return n;\n}\n";
const std::string kTaken =
    "const { price } = require('./m');\nfunction one() { return price(1); }\n";
const std::string kTakenAfter =
    "const { fee } = require('./m');\nfunction one() { return fee(1); }\n";
const std::string kMember = "const m = require('./m');\nfunction two() { return m.price(1); }\n";
const std::string kMemberAfter = "const m = require('./m');\nfunction two() { return m.fee(1); }\n";

/// `hand` hands it out of a CommonJS file, and `after` does once it is renamed.
HandOut common(std::string test, const std::string& hand, const std::string& after) {
    return {std::move(test),
            {{"src/m.js", kPrice + hand}, {"src/a.js", kTaken}, {"src/b.js", kMember}},
            {{"src/m.js", kFee + after}, {"src/a.js", kTakenAfter}, {"src/b.js", kMemberAfter}}};
}

INSTANTIATE_TEST_SUITE_P(
    TheKeyGoesAlong, HandedOutByItsName,
    testing::Values(
        common("Shorthand", "module.exports = { price };\n", "module.exports = { fee };\n"),
        common("Pair", "module.exports = { price: price };\n", "module.exports = { fee: fee };\n"),
        common("QuotedKey", "module.exports = { 'price': price };\n",
               "module.exports = { 'fee': fee };\n"),
        common("InAValue", "module.exports = { price: once(price) };\n",
               "module.exports = { fee: once(fee) };\n"),
        common("BesideASpread", "const x = {};\nmodule.exports = { ...x, price };\n",
               "const x = {};\nmodule.exports = { ...x, fee };\n"),
        common("ByAVariable", "const api = { price };\nmodule.exports = api;\n",
               "const api = { fee };\nmodule.exports = api;\n"),
        common("PutOnAVariable", "const api = {};\napi.price = price;\nmodule.exports = api;\n",
               "const api = {};\napi.fee = fee;\nmodule.exports = api;\n"),
        common("Property", "exports.price = price;\nfunction own() { return exports.price(3); }\n",
               "exports.fee = fee;\nfunction own() { return exports.fee(3); }\n"),
        common("PropertyOfModule", "module.exports.price = price;\n",
               "module.exports.fee = fee;\n"),
        common("QuotedProperty", "exports['price'] = price;\n", "exports['fee'] = fee;\n"),
        common("Chained", "module.exports = exports = { price };\n",
               "module.exports = exports = { fee };\n"),
        common("Assigned", "Object.assign(exports, { price });\n",
               "Object.assign(exports, { fee });\n"),
        common("AndByAFunctionOfTheFile",
               "function make() { return { price }; }\nmodule.exports = { price, make };\n",
               "function make() { return { price: fee }; }\nmodule.exports = { fee, make };\n"),
        HandOut{
            "DefaultObject",
            {{"src/m.js", kPrice + "export default { price };\n"},
             {"src/b.js", "import m from './m';\nexport function two() { return m.price(1); }\n"}},
            {{"src/m.js", kFee + "export default { fee };\n"},
             {"src/b.js", "import m from './m';\nexport function two() { return m.fee(1); }\n"}}},
        HandOut{"TypeScriptExportEquals",
                {{"src/m.ts", "function price(n: number) {\n  return n;\n}\nexport = { price };\n"},
                 {"src/b.ts",
                  "import m = require('./m');\nexport function two() { return m.price(1); }\n"}},
                {{"src/m.ts", "function fee(n: number) {\n  return n;\n}\nexport = { fee };\n"},
                 {"src/b.ts",
                  "import m = require('./m');\nexport function two() { return m.fee(1); }\n"}}},
        HandOut{"LuaField",
                {{"src/m.lua", "local M = {}\nlocal function price(n)\n  return n\nend\n"
                               "M.price = price\nreturn M\n"},
                 {"src/b.lua", "local m = require('src.m')\n"
                               "local function two() return m.price(1) end\nreturn two\n"}},
                {{"src/m.lua", "local M = {}\nlocal function fee(n)\n  return n\nend\n"
                               "M.fee = fee\nreturn M\n"},
                 {"src/b.lua", "local m = require('src.m')\n"
                               "local function two() return m.fee(1) end\nreturn two\n"}}},
        HandOut{
            "LuaTable",
            {{"src/m.lua", "local function price(n)\n  return n\nend\nreturn { price = price }\n"},
             {"src/b.lua", "local m = require('src.m')\n"
                           "local function two() return m.price(1) end\nreturn two\n"}},
            {{"src/m.lua", "local function fee(n)\n  return n\nend\nreturn { fee = fee }\n"},
             {"src/b.lua", "local m = require('src.m')\n"
                           "local function two() return m.fee(1) end\nreturn two\n"}}},
        // Taken out of the module in two steps, which no edge says and no answer told.
        HandOut{"TakenApartInAFunction",
                {{"src/m.js", kPrice + "module.exports = { price };\n"},
                 {"src/b.js", "const m = require('./m');\n"
                              "function two() { const { price } = m; return price(1); }\n"}},
                {{"src/m.js", kFee + "module.exports = { fee };\n"},
                 {"src/b.js", "const m = require('./m');\n"
                              "function two() { const { fee: price } = m; return price(1); }\n"}}},
        HandOut{"TakenApartOfAnEsModule",
                {{"src/m.js", "export " + kPrice},
                 {"src/b.js", "import * as m from './m';\nconst { price } = m;\n"
                              "export function two() { return price(1); }\n"}},
                {{"src/m.js", "export " + kFee},
                 {"src/b.js", "import * as m from './m';\nconst { fee: price } = m;\n"
                              "export function two() { return price(1); }\n"}}}),
    [](const auto& test) { return test.param.test; });

INSTANTIATE_TEST_SUITE_P(
    TheKeyIsTheDefinition, HandedOutByItsName,
    testing::Values(
        HandOut{"Property",
                {{"src/m.js", "exports.price = (n) => n;\n"}, {"src/b.js", kMember}},
                {{"src/m.js", "exports.fee = (n) => n;\n"}, {"src/b.js", kMemberAfter}}},
        HandOut{
            "Method",
            {{"src/m.js", "module.exports = { price(n) { return n; } };\n"}, {"src/b.js", kMember}},
            {{"src/m.js", "module.exports = { fee(n) { return n; } };\n"},
             {"src/b.js", kMemberAfter}}},
        HandOut{
            "Function",
            {{"src/m.js", "module.exports = { price: (n) => n };\n"}, {"src/b.js", kMember}},
            {{"src/m.js", "module.exports = { fee: (n) => n };\n"}, {"src/b.js", kMemberAfter}}},
        HandOut{"VariableAndProperty",
                {{"src/m.js", "var price = exports.price = function (n) { return n; };\n"},
                 {"src/b.js", kMember}},
                {{"src/m.js", "var fee = exports.fee = function (n) { return n; };\n"},
                 {"src/b.js", kMemberAfter}}},
        // Nobody else takes it, and the file reads its own: no other name is left to read.
        HandOut{"PropertyReadBesideIt",
                {{"src/m.js", "exports.price = (n) => n;\nexports.go = () => exports.price(1);\n"}},
                {{"src/m.js", "exports.fee = (n) => n;\nexports.go = () => exports.fee(1);\n"}}},
        HandOut{"MethodReadBesideIt",
                {{"src/m.js", "module.exports = { price(n) { return n; } };\n"
                              "function go() { return module.exports.price(1); }\n"}},
                {{"src/m.js", "module.exports = { fee(n) { return n; } };\n"
                              "function go() { return module.exports.fee(1); }\n"}}},
        HandOut{"LuaFunctionReadBesideIt",
                {{"src/m.lua", "local M = {}\nfunction M.price(n) return n end\n"
                               "function M.go() return M.price(1) end\nreturn M\n"}},
                {{"src/m.lua", "local M = {}\nfunction M.fee(n) return n end\n"
                               "function M.go() return M.fee(1) end\nreturn M\n"}}},
        HandOut{"LuaFieldReadBesideIt",
                {{"src/m.lua", "local M = {}\nM.price = function(n) return n end\n"
                               "function M.go() return M.price(1) end\nreturn M\n"}},
                {{"src/m.lua", "local M = {}\nM.fee = function(n) return n end\n"
                               "function M.go() return M.fee(1) end\nreturn M\n"}}}),
    [](const auto& test) { return test.param.test; });

// Counter-examples: the key is somebody else's name for it.
INSTANTIATE_TEST_SUITE_P(
    TheKeyStays, HandedOutByItsName,
    testing::Values(
        // A framework's or a library's user reads it, and nothing here.
        HandOut{"NobodyTakesTheShorthand",
                {{"src/m.js", kPrice + "module.exports = { price };\n"}},
                {{"src/m.js", kFee + "module.exports = { price: fee };\n"}}},
        HandOut{"NobodyTakesTheProperty",
                {{"src/m.js", kPrice + "exports.price = price;\n"}},
                {{"src/m.js", kFee + "exports.price = fee;\n"}}},
        HandOut{"NobodyTakesThePropertyThatIsReadBesideIt",
                {{"src/m.js", kPrice + "exports.price = price;\n"
                                       "exports.go = () => exports.price(1);\n"}},
                {{"src/m.js", kFee + "exports.price = fee;\n"
                                     "exports.go = () => exports.price(1);\n"}}},
        HandOut{"NobodyTakesTheLuaFieldThatIsReadBesideIt",
                {{"src/m.lua", "local M = {}\nlocal function price(n) return n end\n"
                               "M.price = price\nfunction M.go() return M.price(1) end\n"
                               "return M\n"}},
                {{"src/m.lua", "local M = {}\nlocal function fee(n) return n end\n"
                               "M.price = fee\nfunction M.go() return M.price(1) end\n"
                               "return M\n"}}},
        HandOut{"AnotherName",
                {{"src/m.js", kPrice + "module.exports = { cost: price };\n"},
                 {"src/b.js", "const m = require('./m');\nfunction two() { return m.cost(1); }\n"}},
                {{"src/m.js", kFee + "module.exports = { cost: fee };\n"}}},
        HandOut{"AnArgument",
                {{"src/m.js",
                  "export " + kPrice + "export function go(run) { return run({ price }); }\n"},
                 {"src/b.js",
                  "import { price } from './m';\nexport function two() { return price(1); }\n"}},
                {{"src/m.js",
                  "export " + kFee + "export function go(run) { return run({ price: fee }); }\n"},
                 {"src/b.js",
                  "import { fee } from './m';\nexport function two() { return fee(1); }\n"}}},
        HandOut{"AnObjectOfTheFile",
                {{"src/m.js",
                  kPrice + "const api = { price };\nfunction two() { return api.price(1); }\n"}},
                {{"src/m.js", kFee + "const api = { price: fee };\n"
                                     "function two() { return api.price(1); }\n"}}},
        // Kept where it is taken from the file that hands it on, so that one goes on calling it so.
        HandOut{
            "HandedOnAndKept",
            {{"src/m.js", kPrice + "module.exports = { price };\n"},
             {"src/index.js", "const { price } = require('./m');\nmodule.exports = { price };\n"},
             {"src/c.js",
              "const i = require('./index');\nfunction two() { return i.price(1); }\n"}},
            {{"src/m.js", kFee + "module.exports = { fee };\n"},
             {"src/index.js",
              "const { fee } = require('./m');\nmodule.exports = { price: fee };\n"}},
            R"(,"keep":["src/c.js:2"])"}),
    [](const auto& test) { return test.param.test; });

INSTANTIATE_TEST_SUITE_P(
    AllowedItGoesAlong, HandedOutByItsName,
    testing::Values(
        HandOut{
            "HandedOn",
            {{"src/m.js", kPrice + "module.exports = { price };\n"},
             {"src/index.js", "const { price } = require('./m');\nmodule.exports = { price };\n"},
             {"src/c.js",
              "const i = require('./index');\nfunction two() { return i.price(1); }\n"}},
            {{"src/m.js", kFee + "module.exports = { fee };\n"},
             {"src/index.js", "const { fee } = require('./m');\nmodule.exports = { fee };\n"},
             {"src/c.js", "const i = require('./index');\nfunction two() { return i.fee(1); }\n"}},
            R"(,"allow_heuristic":true)"},
        HandOut{"OfAnObjectThatIsExported",
                {{"src/m.js", kPrice + "export const api = { price };\n"},
                 {"src/b.js",
                  "import { api } from './m';\nexport function two() { return api.price(1); }\n"}},
                {{"src/m.js", kFee + "export const api = { fee };\n"},
                 {"src/b.js",
                  "import { api } from './m';\nexport function two() { return api.fee(1); }\n"}},
                R"(,"allow_heuristic":true)"},
        HandOut{"ByAHelper",
                {{"src/m.js", kPrice + "expose(module, { price });\n"}, {"src/b.js", kMember}},
                {{"src/m.js", kFee + "expose(module, { fee });\n"}, {"src/b.js", kMemberAfter}},
                R"(,"allow_heuristic":true)"}),
    [](const auto& test) { return test.param.test; });

INSTANTIATE_TEST_SUITE_P(
    Unproven, HandedOutSomehow,
    testing::Values(HandOut{"ByAHelper",
                            {{"src/m.js", kPrice + "expose(module, { price });\n"},
                             {"src/b.js", kMember}},
                            {}},
                    // `m.price` is what `other` is.
                    HandOut{"TheNameIsAnothers",
                            {{"src/m.js", kPrice + "module.exports = { price: other };\n"},
                             {"src/b.js", kMember}},
                            {}}),
    [](const auto& test) { return test.param.test; });

} // namespace
