// The table-driven argument parser: flags with and without values, operand
// counts, and errors that name the argument.
#include "cli/args.hpp"

#include <gtest/gtest.h>

#include <vector>

namespace ulsp::cli {
namespace {

const std::vector<VerbSpec>& table() {
    static const std::vector<VerbSpec> verbs{
        {"search", "<query...>", "search", {{"--json", false, ""}, {"--limit", true, ""}}, 1},
        {"path", "<a> <b>", "path", {}, 2, 2},
    };
    return verbs;
}

core::Result<Parsed> parse(std::vector<std::string_view> args) {
    return parse_args(args, table());
}

TEST(EngineCliArgs, FlagsTakeValuesBothWays) {
    const auto a = parse({"search", "x", "--limit", "5", "y", "--json"}).value();
    EXPECT_EQ(a.verb->name, "search");
    EXPECT_EQ(a.positional, (std::vector<std::string>{"x", "y"}));
    EXPECT_EQ(a.number("--limit", 1), 5U);
    EXPECT_TRUE(a.has("--json"));
    const auto b = parse({"search", "--limit=7", "x"}).value();
    EXPECT_EQ(b.number("--limit", 1), 7U);
    EXPECT_EQ(b.number("--depth", 3), 3U);
    const auto c = parse({"search", "--", "--json"}).value();
    EXPECT_EQ(c.positional, std::vector<std::string>{"--json"});
    EXPECT_FALSE(c.has("--json"));
}

TEST(EngineCliArgs, BadUsageNamesTheArgument) {
    const auto expect_error = [](const std::vector<std::string_view>& args,
                                 std::string_view needle) {
        const auto r = parse(args);
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code(), core::ErrorCode::config);
        EXPECT_NE(std::string(r.error().what()).find(needle), std::string::npos)
            << r.error().what();
    };
    expect_error({}, "no command");
    expect_error({"frob"}, "'frob'");
    expect_error({"search"}, "got 0 operands");
    expect_error({"path", "a"}, "got 1 operands");
    expect_error({"search", "x", "--nope"}, "'--nope'");
    expect_error({"search", "x", "--limit"}, "--limit needs a value");
    expect_error({"search", "x", "--json=1"}, "--json takes no value");
    EXPECT_THROW(
        static_cast<void>(parse({"search", "x", "--limit", "-3"}).value().number("--limit", 1)),
        UsageError);
    EXPECT_THROW(
        static_cast<void>(parse({"search", "x", "--limit", "0"}).value().number("--limit", 1)),
        UsageError);
}

TEST(EngineCliArgs, UsageListsEveryVerbAndTheExitCodes) {
    const std::string text = usage_text(table());
    EXPECT_NE(text.find("ulsp search <query...>"), std::string::npos);
    EXPECT_NE(text.find("ulsp path <a> <b>"), std::string::npos);
    EXPECT_NE(text.find("3 index unusable"), std::string::npos);
}

} // namespace
} // namespace ulsp::cli
