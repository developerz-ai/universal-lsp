// Which files the patterns of routes are run on (parse/route_patterns.hpp).
#include "analysis/parse/route_patterns.hpp"
#include "routes_served.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <string>

namespace {

using namespace ulsp::analysis::parse;

TEST(RoutePatterns, AreTakenOutOfTheQuery) {
    const auto s = split_route_patterns("; a comment\n(a) @definition.function\n"
                                        "(b (c) @route.path (#set! route.text \"get (\\\"/\"))"
                                        " @definition.route\n(d) @route.prefix\n");
    EXPECT_EQ(s.rest, "(a) @definition.function\n");
    EXPECT_NE(s.routes.find("@definition.route"), std::string::npos);
    EXPECT_NE(s.routes.find("@route.prefix"), std::string::npos);
    EXPECT_TRUE(s.text.found_in("app.get(\n  \"/users\", show)"));
    EXPECT_FALSE(s.text.found_in("map.get(\"users\")"));
    const auto none = split_route_patterns("(a) @definition.function\n");
    EXPECT_EQ(none.rest, "(a) @definition.function\n");
    EXPECT_TRUE(none.routes.empty());
    EXPECT_FALSE(none.text.found_in("get"));
}

TEST(RoutePatterns, AWordIsWholeAndATailSkipsBlanks) {
    RouteText text;
    text.need("get|post ('/ (`/");
    text.need("@GET");
    text.need("draw");
    EXPECT_TRUE(text.found_in("x.post ( '/a'"));
    EXPECT_TRUE(text.found_in("x.get(`/a`"));
    EXPECT_TRUE(text.found_in("@GET public"));
    EXPECT_TRUE(text.found_in("routes.draw do"));
    EXPECT_FALSE(text.found_in("budget('/a') forget('/a') GET withdraw drawing"));
    EXPECT_FALSE(text.found_in("get"));
    EXPECT_FALSE(text.found_in("get("));
    EXPECT_FALSE(text.found_in(""));
}

TEST(RoutePatterns, WhereAWordStandsNarrowsIt) {
    const auto found = [](std::string_view spec, std::string_view source) {
        RouteText text;
        text.need(spec);
        return text.found_in(source);
    };
    EXPECT_TRUE(found("@.get (\"/", "@app.get(\"/x\")"));
    EXPECT_TRUE(found("@.get (\"/", "@self.app.get(\"/x\")"));
    EXPECT_FALSE(found("@.get (\"/", "client.get(\"/x\")"));
    EXPECT_FALSE(found("@.get (\"/", "@get(\"/x\")"));
    EXPECT_TRUE(found("[get (\"/", "#[get(\"/x\")]"));
    EXPECT_FALSE(found("[get (\"/", "server.get(\"/x\")"));
    EXPECT_TRUE(found("!get {", "get { call() }"));
    EXPECT_FALSE(found("!get {", "memo.get { call() }"));
    EXPECT_TRUE(found("~outer|app .get('/ .post('/", "userRouter\n  .post('/x', f)"));
    EXPECT_FALSE(found("~outer|app .get('/ .post('/", "client.get('/x') outer app.use('/x')"));
    EXPECT_TRUE(found("~outer .get('/", "router?.get('/x', f)"));
    EXPECT_FALSE(found("~outer .get('/", "router?get('/x', f)"));
}

TEST(RoutePatterns, ACommentOrABlankInsideTheSyntaxHidesNoRoute) {
    const auto found = [](std::string_view spec, std::string_view source) {
        RouteText text;
        text.need(spec);
        return text.found_in(source);
    };
    EXPECT_TRUE(found("~outer|app .get('/", "router\n  // users\n  .get('/x', f)"));
    EXPECT_TRUE(found("~outer|app .get('/", "app /* a */ . /* b */ get( /* c */ '/x', f)"));
    EXPECT_TRUE(found("@.get ('/", "@app.get(  # one\n    '/x')"));
    EXPECT_TRUE(found("app .get(\"/", "app -- the server\n  .get(\"/x\")"));
    EXPECT_TRUE(found("[get (\"/", "#[ get(\"/x\")]"));
    EXPECT_TRUE(found("@GET", "@ GET"));
    EXPECT_TRUE(found("app .get('/", "app.get('/*', f)"));
    EXPECT_TRUE(found("app .get('/", "app.get('//x', f)"));
    EXPECT_FALSE(found("~outer|app .get('/", "app // .get('/x')\n"));
    EXPECT_FALSE(found("~outer|app .get('/", "app /* .get('/x') */"));
    EXPECT_FALSE(found("[get (\"/", "x = y\n get(\"/x\")"));
    // A comment too long to look past lets the file through, and costs no more.
    EXPECT_TRUE(found("app .get('/", "app /*" + std::string(2000, ' ') + "*/ .get('/x')"));
    EXPECT_TRUE(found("app .get('/", "app // " + std::string(2000, 'x') + "\n.get('/x')"));
    EXPECT_FALSE(found("app .get('/", "app // x"));
}

TEST(RoutePatterns, OnlyCapturesAndPredicatesCountNotCommentsOrStrings) {
    const auto s = split_route_patterns("(a ; was @route.path\n) @reference.call\n"
                                        "(b \"@route.x\") @reference.call\n");
    EXPECT_TRUE(s.routes.empty());
    EXPECT_EQ(s.rest,
              "(a ; was @route.path\n) @reference.call\n(b \"@route.x\") @reference.call\n");
    // A commented-out gate is none: the pattern runs everywhere.
    const auto gate = split_route_patterns("(b) @definition.route\n"
                                           "; (#set! route.text \"never\")\n");
    EXPECT_TRUE(gate.text.found_in("app.get('/x')"));
    const auto real =
        split_route_patterns("((b) @definition.route (#set! route.text \"get ; x\"))\n");
    EXPECT_TRUE(real.text.found_in("get ;"));
    EXPECT_FALSE(real.text.found_in("app.post('/x')"));
}

TEST(RoutePatterns, ADecoratorsDotsMayHaveBlanksAround) {
    const auto found = [](std::string_view spec, std::string_view source) {
        RouteText text;
        text.need(spec);
        return text.found_in(source);
    };
    EXPECT_TRUE(found("@.get (\"/", "@app. get(\"/x\")"));
    EXPECT_TRUE(found("@.get (\"/", "@ app .get(\"/x\")"));
    EXPECT_TRUE(found("@.get (\"/", "@app\\\n  .get(\"/x\")"));
    EXPECT_FALSE(found("@.get (\"/", "@app(x).get(\"/x\")"));
    EXPECT_FALSE(found("@.get (\"/", "@app\nx.get(\"/x\")"));
    // The query finds what the gate lets through.
    EXPECT_EQ(
        ulsp::analysis::test::served({{"main.py", "from fastapi import FastAPI\napp = FastAPI()\n"
                                                  "@app. get(\"/x\")\ndef x():\n    pass\n"}}),
        "GET /x -> main.py:x\n");
}

TEST(RoutePatterns, ALongChainIsReadOnce) {
    RouteText text;
    text.need("@.get (\"/");
    std::string chain = "obj";
    for (int i = 0; i < 50'000; ++i) {
        chain += ".get";
    }
    const auto start = std::chrono::steady_clock::now();
    EXPECT_FALSE(text.found_in(chain));
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds{1});
}

TEST(RoutePatterns, APatternThatSaysNothingIsAlwaysRun) {
    EXPECT_TRUE(split_route_patterns("(b) @definition.route\n").text.found_in(""));
}

TEST(RoutePatterns, APythonLineContinuationIsBlank) {
    RouteText text;
    text.need("@.get ('/");
    EXPECT_TRUE(text.found_in("@app.get \\\n('/x')"));
    EXPECT_TRUE(text.found_in("@app.get\\\r\n  ('/x')"));
    EXPECT_FALSE(text.found_in("@app.get \\ x ('/x')"));
}

TEST(RoutePatterns, ANonAsciiNameIsAWord) {
    RouteText text;
    text.need("@.get ('/");
    EXPECT_TRUE(text.found_in("@\xe5\xba\x94\xe7\x94\xa8.get('/x')"));
    EXPECT_TRUE(text.found_in("@app.\xc3\xa9t\xc3\xa9.get('/x')"));
}

// A form feed is a blank to Python, as a tab is.
TEST(RoutePatterns, AFormFeedIsBlank) {
    RouteText text;
    text.need("@.get (\"/");
    EXPECT_TRUE(text.found_in("@app.\fget(\"/x\")"));
    EXPECT_TRUE(text.found_in("@app\v.get\f(\"/x\")"));
}

// Rust's block comments nest; where one does, what follows is not read and
// the file is let through. A comment between `[` and the word hides nothing.
TEST(RoutePatterns, ACommentInAnAttributeHidesNoRoute) {
    RouteText text;
    text.need("[get (\"/");
    EXPECT_TRUE(text.found_in("#[get /* outer /* inner */ outer */ (\"/x\")] fn x() {}"));
    EXPECT_TRUE(text.found_in("#[/* note */ get(\"/x\")] async fn x() {}"));
    EXPECT_TRUE(text.found_in("#[/* outer /* inner */ outer */ get(\"/x\")] async fn show() {}"));
    EXPECT_TRUE(text.found_in("#[ /* a */ /* b */\n get(\"/x\")] fn x() {}"));
    EXPECT_FALSE(text.found_in("/* [ */ get(\"/x\")"));
    EXPECT_TRUE(text.found_in("#[/*" + std::string(4096, 'x') + "*/ get(\"/x\")] fn x() {}"));
}

// A pattern that captures facts of its own stays where every file runs it,
// route captures and all: taken out, they would run on none.
TEST(RoutePatterns, APatternOfOtherFactsStaysInTheQuery) {
    const auto s = split_route_patterns("((identifier) @reference.call @route.path)\n");
    EXPECT_EQ(s.rest, "((identifier) @reference.call @route.path)\n");
    EXPECT_TRUE(s.routes.empty());
    const auto mixed =
        split_route_patterns("((identifier) @reference.call @route.path)\n(b) @definition.route\n");
    EXPECT_EQ(mixed.rest, "((identifier) @reference.call @route.path)\n");
    EXPECT_EQ(mixed.routes, "(b) @definition.route\n");
}

} // namespace
