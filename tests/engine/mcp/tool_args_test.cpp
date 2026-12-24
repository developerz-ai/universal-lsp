// A tool's arguments, declared once: the schema `tools/list` prints and the check every
// call goes through say the same.
#include "engine/mcp/tool_args.hpp"

#include <gtest/gtest.h>

namespace ulsp::mcp {
namespace {

const Arguments& declared() {
    static const Arguments all{
        arg::required(arg::text("query", "What to find", 10)),
        arg::choice("mode", {"near", "far"}, "near"),
        arg::integer("limit", 1, 100, 20),
        arg::integer("epoch", 0, INT64_MAX, std::nullopt),
        arg::flag("deep", "Look further"),
        arg::list("paths", 2),
        arg::object("rules", {arg::text("inside"), arg::object("not", {arg::text("inside")})}),
        arg::text("cursor"),
    };
    return all;
}

ToolArgs read(std::string_view json) {
    // The value keeps its document alive.
    return {rpc::JsonDoc::parse(json).root(), "find", declared()};
}

BadArgument refusal(std::string_view json) {
    try {
        static_cast<void>(read(json));
    } catch (const BadArgument& e) {
        return e;
    }
    ADD_FAILURE() << "accepted " << json;
    return {"", "", ""};
}

TEST(EngineMcpArgs, TheSchemaIsClosedAndHasEveryLimitChoiceAndDefault) {
    rpc::MutDoc doc;
    EXPECT_EQ(doc.write(input_schema(doc, declared())),
              R"({"type":"object","properties":{)"
              R"("query":{"type":"string","maxLength":10,"description":"What to find"},)"
              R"("mode":{"type":"string","enum":["near","far"],"default":"near"},)"
              R"("limit":{"type":"integer","minimum":1,"maximum":100,"default":20},)"
              R"("epoch":{"type":"integer","minimum":0},)"
              R"("deep":{"type":"boolean","default":false,"description":"Look further"},)"
              R"("paths":{"type":"array","items":{"type":"string"},"maxItems":2},)"
              R"("rules":{"type":"object","properties":{"inside":{"type":"string"},)"
              R"("not":{"type":"object","properties":{"inside":{"type":"string"}},)"
              R"("additionalProperties":false}},"additionalProperties":false},)"
              R"("cursor":{"type":"string"}},"required":["query"],"additionalProperties":false})");
}

TEST(EngineMcpArgs, WhatACallLeavesOutIsTheDeclaredDefault) {
    for (const char* call : {R"({"query":"x"})", R"({"query":"x","limit":null,"mode":null})"}) {
        const auto args = read(call);
        EXPECT_EQ(args.text("mode"), "near");
        EXPECT_EQ(args.count("limit"), 20U);
        EXPECT_FALSE(args.flag("deep"));
        EXPECT_FALSE(args.has("limit"));
        EXPECT_EQ(args.optional_integer("epoch"), std::nullopt);
        EXPECT_TRUE(args.list("paths").empty());
        EXPECT_EQ(args.object("rules").object("not").text("inside"), "");
        EXPECT_EQ(args.cursor(), 0U);
    }
}

TEST(EngineMcpArgs, WhatACallPassesIsRead) {
    const auto args = read(R"({"query":"x","mode":"far","limit":3,"epoch":0,"deep":true,)"
                           R"("paths":["a","b"],"rules":{"not":{"inside":"y"}},"cursor":"p40"})");
    EXPECT_EQ(args.text("query"), "x");
    EXPECT_EQ(args.text("mode"), "far");
    EXPECT_EQ(args.count("limit"), 3U);
    EXPECT_EQ(args.optional_integer("epoch"), 0);
    EXPECT_TRUE(args.flag("deep"));
    EXPECT_EQ(args.list("paths"), (std::vector<std::string>{"a", "b"}));
    EXPECT_EQ(args.object("rules").object("not").text("inside"), "y");
    EXPECT_EQ(args.cursor(), 40U);
    EXPECT_EQ(read(R"({"query":"x","paths":"a"})").list("paths"), std::vector<std::string>{"a"})
        << "one string is a list of one";
}

TEST(EngineMcpArgs, EveryRefusalSaysWhatWasExpected) {
    const auto expect = [](std::string_view call, std::string_view problem, std::string_view fix) {
        const auto e = refusal(call);
        EXPECT_NE(e.problem().find(problem), std::string::npos) << e.problem();
        EXPECT_NE(e.fix().find(fix), std::string::npos) << e.fix();
    };
    expect(R"({})", "'query' is required", "What to find");
    expect(R"({"query":""})", "'query' is empty", "non-empty");
    expect(R"({"query":"x","limt":3})", "unknown argument 'limt'; did you mean limit?",
           "query, mode, limit");
    expect(R"({"query":7})", "'query' must be a string, got number", "pass a string");
    expect(R"({"query":"12345678901"})", "'query' has 11 characters; the limit is 10", "shorten");
    expect(R"({"query":"x","mode":"farr"})", "'mode' is \"farr\"", "use one of: near, far");
    expect(R"({"query":"x","limit":"3"})", "'limit' must be an integer, got string",
           "from 1 to 100");
    expect(R"({"query":"x","limit":101})", "'limit' is 101", "from 1 to 100");
    expect(R"({"query":"x","limit":2.5})", "'limit' must be an integer", "from 1 to 100");
    expect(R"({"query":"x","epoch":-1})", "'epoch' is -1, outside 0..", "from 0 up");
    expect(R"({"query":"x","epoch":18446744073709551615})", "18446744073709551615", "from 0 up");
    expect(R"({"query":"x","deep":"yes"})", "'deep' must be true or false, got string",
           "JSON boolean");
    expect(R"({"query":"x","paths":["a","b","c"]})", "'paths' has 3 items; the limit is 2",
           "split");
    expect(R"({"query":"x","paths":["a",1]})", "'paths[1]' must be a string", "pass a string");
    expect(R"({"query":"x","rules":[]})", "'rules' must be an object, got array", "object");
    expect(R"({"query":"x","rules":{"not":{"outside":"y"}}})",
           "unknown argument 'rules.not.outside'", "inside");
    EXPECT_THROW(static_cast<void>(read(R"({"query":"x","cursor":"40"})").cursor()), BadArgument);
    EXPECT_THROW(static_cast<void>(read("[1]")), BadArgument);
}

// maxLength is characters in JSON Schema: a client that checks the schema and this
// server refuse the same strings.
TEST(EngineMcpArgs, ALengthIsCountedInCharacters) {
    EXPECT_EQ(read(R"({"query":"éééééééééé"})").text("query").size(), 20U);
    EXPECT_NE(refusal(R"({"query":"ééééééééééé"})").problem().find("11 characters"),
              std::string::npos);
}

TEST(EngineMcpArgs, ALongValueIsCutInTheMessageAtACharacter) {
    const std::string value = std::string(79, 'x') + "é" + std::string(100, 'y');
    const auto e = refusal(R"({"query":"x","mode":")" + value + "\"}");
    EXPECT_NE(e.problem().find(std::string(79, 'x') + "...\""), std::string::npos) << e.problem();
}

TEST(EngineMcpArgs, ADeclarationThatContradictsItselfIsABug) {
    EXPECT_NO_THROW(check_declaration("find", declared()));
    for (const Arguments& bad : {
             Arguments{arg::text("a"), arg::text("a")},
             Arguments{arg::integer("a", 1, 5, 6)},
             Arguments{arg::choice("a", {"x"}, "y")},
             Arguments{arg::list("a", 0)},
             Arguments{arg::required(arg::flag("a", ""))},
             Arguments{arg::object("a", {arg::text("b"), arg::text("b")})},
         }) {
        EXPECT_THROW(check_declaration("find", bad), core::InvariantError);
    }
    const auto args = read(R"({"query":"x"})");
    EXPECT_THROW(static_cast<void>(args.text("nope")), core::InvariantError);
    EXPECT_THROW(static_cast<void>(args.text("limit")), core::InvariantError);
    EXPECT_THROW(static_cast<void>(args.integer("epoch")), core::InvariantError);
}

} // namespace
} // namespace ulsp::mcp
