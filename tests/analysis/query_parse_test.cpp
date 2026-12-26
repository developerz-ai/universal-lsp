// What a query is split into: names, a path, a route, the words of a question.
#include "analysis/search/query_parse.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

namespace search = ulsp::analysis::search;
using search::parse_query;
using search::split_identifier;

TEST(QueryParse, SplitsIdentifiersAtCamelSnakeDigitAndAcronymBoundaries) {
    EXPECT_EQ(split_identifier("parseHTTPRequest2_v"),
              (std::vector<std::string>{"parse", "http", "request", "2", "v"}));
    EXPECT_EQ(split_identifier("find_by_email"), (std::vector<std::string>{"find", "by", "email"}));
}

TEST(QueryParse, SeparatesPathQualifiedNamesAndQuestionWords) {
    const auto q = parse_query("src/app.ts:App.run");
    EXPECT_EQ(q.path, "src/app.ts");
    EXPECT_EQ(q.qualified, (std::vector<std::string>{"App.run"}));
    EXPECT_EQ(q.names, (std::vector<std::string>{"run"}));

    const auto cpp = parse_query("Store::get");
    EXPECT_EQ(cpp.qualified, (std::vector<std::string>{"Store.get"}));

    const auto nl = parse_query("where is the config loaded?");
    EXPECT_TRUE(nl.question);
    EXPECT_EQ(nl.names, (std::vector<std::string>{"config", "loaded"}));
    EXPECT_EQ(nl.terms, (std::vector<std::string>{"config", "load"}));
}

TEST(QueryParse, AMethodBeforeAPathIsTheRoutes) {
    const auto route = search::parse_query("what handles POST /queues/:name/pause");
    EXPECT_EQ(route.path, "/queues/:name/pause");
    EXPECT_EQ(route.method, "POST");
    EXPECT_EQ(route.names, std::vector<std::string>{"handles"});
    for (const std::string methods : {"PUT|PATCH", "ANY"}) { // as a route is shown
        const auto shown = search::parse_query(methods + " /queues/:name");
        EXPECT_EQ(shown.method, methods);
        EXPECT_EQ(shown.names, std::vector<std::string>{});
    }
    const auto name = search::parse_query("POST queue");
    EXPECT_EQ(name.method, "");
    EXPECT_EQ(name.names, (std::vector<std::string>{"POST", "queue"}));
}

TEST(QueryParse, ABracketAroundAWordIsNoCode) {
    const auto q = search::parse_query("what tells the runtime (Node, Cloudflare Workers) apart");
    EXPECT_EQ(q.words, (std::vector<std::string>{"tells", "runtime", "Node", "Cloudflare",
                                                 "Workers", "apart"}));
    EXPECT_EQ(search::parse_query("(Node)").names, std::vector<std::string>{"Node"});
    EXPECT_EQ(search::parse_query("run()").names, std::vector<std::string>{"run"});
    EXPECT_EQ(search::parse_query("(*Store).Get").names, std::vector<std::string>{"Get"});
}

// `which function opens it`: a function is looked for, not something about functions.
TEST(QueryParse, TheKindAskedForIsNoWordToFind) {
    using Terms = std::vector<std::string>;
    EXPECT_EQ(search::parse_query("which function opens the door").terms, (Terms{"open", "door"}));
    EXPECT_EQ(search::parse_query("how is a function opened").terms, (Terms{"function", "open"}));
    EXPECT_EQ(search::parse_query("which function").terms, (Terms{"function"}));
}

TEST(QueryParse, StemmingMeetsInOneForm) {
    EXPECT_EQ(search::stem("handled"), search::stem("handle"));
    EXPECT_EQ(search::stem("parses"), search::stem("parse"));
    EXPECT_EQ(search::stem("entries"), search::stem("entry"));
}

} // namespace
