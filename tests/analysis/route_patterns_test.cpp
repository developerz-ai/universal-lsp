// Which files the patterns of routes are run on (parse/route_patterns.hpp).
#include "analysis/parse/route_patterns.hpp"

#include <gtest/gtest.h>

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
}

TEST(RoutePatterns, APatternThatSaysNothingIsAlwaysRun) {
    EXPECT_TRUE(split_route_patterns("(b) @definition.route\n").text.found_in(""));
}

} // namespace
