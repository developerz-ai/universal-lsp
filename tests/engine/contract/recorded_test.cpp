// The guard itself: what counts as a break of the recorded contract, and what does not.
#include "recorded.hpp"

#include <gtest/gtest.h>

namespace ulsp::test {
namespace {

using Lines = std::vector<std::string>;

constexpr std::string_view tools =
    R"({"tools":[{"name":"find","description":"Finds","inputSchema":{"properties":{)"
    R"("query":{"type":"string"},"mode":{"enum":["near","far"],"default":"near"},)"
    R"("limit":{"minimum":1,"maximum":100}},"required":["query"]}}]})";

std::string with(std::string_view from, std::string_view to) {
    std::string out(tools);
    const auto at = out.find(from);
    EXPECT_NE(at, std::string::npos) << from;
    return out.replace(at, from.size(), to);
}

TEST(EngineContractRecorded, ANameGoneOrAValueChangedIsABreak) {
    EXPECT_EQ(broken(tools, tools), Lines{});
    EXPECT_EQ(broken(tools, with(R"("query":{)", R"("text":{)")),
              Lines{"gone: tools[find].inputSchema.properties.query.type = string"});
    EXPECT_EQ(broken(tools, with(R"("name":"find")", R"("name":"look")")).size(), 8U)
        << "a renamed tool is each of its names gone";
    EXPECT_EQ(broken(tools, with(R"("default":"near")", R"("default":"far")")),
              Lines{"changed: tools[find].inputSchema.properties.mode.default was near, is far"});
    EXPECT_EQ(broken(tools, with(R"(["near","far"])", R"(["near"])")),
              Lines{"gone: tools[find].inputSchema.properties.mode.enum[far]"});
    EXPECT_EQ(broken(tools, with(R"("maximum":100)", R"("maximum":50)")).size(), 1U);
}

TEST(EngineContractRecorded, MoreIsNoBreak) {
    EXPECT_EQ(broken(tools, with("Finds", "Finds things")), Lines{});
    EXPECT_EQ(broken(tools, with(R"("near","far")", R"("far","near","wide")")), Lines{});
    EXPECT_EQ(broken(tools, with(R"("maximum":100)", R"("maximum":500)")), Lines{});
    EXPECT_EQ(broken(tools, with(R"("query":{)", R"("deep":{"type":"boolean"},"query":{)")),
              Lines{});
    EXPECT_EQ(broken(tools,
                     with(R"({"name":"find")", R"({"name":"new","inputSchema":{"required":["x"]}},)"
                                               R"({"name":"find")")),
              Lines{});
}

TEST(EngineContractRecorded, ANewDemandIsABreak) {
    EXPECT_EQ(broken(tools, with(R"(["query"])", R"(["query","mode"])")),
              Lines{"now required: tools[find].inputSchema.required[mode]"});
    constexpr std::string_view cli =
        R"({"commands":[{"name":"go","flags":[{"name":"--a","required":false}]}]})";
    EXPECT_EQ(broken(cli, R"({"commands":[{"name":"go","flags":[{"name":"--a","required":false},)"
                          R"({"name":"--b","required":true}]}]})"),
              Lines{"now required: commands[go].flags[--b].required"});
    EXPECT_EQ(broken(cli, R"({"commands":[{"name":"go","flags":[{"name":"--a","required":false},)"
                          R"({"name":"--b","required":false}]}]})"),
              Lines{});
}

// A caller who passed "wide", or 200, or a long text, and was answered.
TEST(EngineContractRecorded, ANewLimitOnAnOldArgumentIsABreak) {
    const std::string at = "now limited: tools[find].inputSchema.properties.";
    EXPECT_EQ(broken(tools, with(R"("query":{)", R"("query":{"maxLength":10,)")),
              Lines{at + "query.maxLength = 10"});
    EXPECT_EQ(broken(tools, with(R"("query":{)", R"("query":{"enum":["a.b","c"],)")),
              (Lines{at + "query.enum[a.b]", at + "query.enum[c]"}));
    EXPECT_EQ(
        broken(tools, with(R"("query":{)", R"("new":{"type":"string","maxLength":9},"query":{)")),
        Lines{})
        << "a new argument may have any";
    constexpr std::string_view cli =
        R"({"commands":[{"name":"go","flags":[{"name":"--a","choices":[],"min":1}]}]})";
    EXPECT_EQ(broken(cli, R"({"commands":[{"name":"go","flags":)"
                          R"([{"name":"--a","choices":["x"],"min":1,"max":5}]}]})"),
              (Lines{"now limited: commands[go].flags[--a].choices[x]",
                     "now limited: commands[go].flags[--a].max = 5"}));
}

TEST(EngineContractRecorded, ADefaultSaidInWordsIsOne) {
    const std::string was =
        with(R"("query":{)", R"("query":{"description":"Files; default 4 or 8",)");
    const auto now = [&](std::string_view text) {
        return with(R"("query":{)", R"("query":{"description":")" + std::string(text) + R"(",)");
    };
    const std::string changed =
        "changed: the default in tools[find].inputSchema.properties.query.description was 4, 8, "
        "is ";
    EXPECT_EQ(broken(was, now("How many files (Default: 4, or 8 when large); at most 20")),
              Lines{});
    EXPECT_EQ(broken(was, now("Files; default 4 or 9")), Lines{changed + "4, 9"});
    EXPECT_EQ(broken(was, now("Files")), Lines{changed + "not said"});
    EXPECT_EQ(broken(now("Files"), was), Lines{}) << "said for the first time";
}

TEST(EngineContractRecorded, ACommandLineIsReadByPlaceAndByExitCode) {
    constexpr std::string_view cli =
        R"({"commands":[{"name":"go","operands":[{"name":"from","required":true},)"
        R"({"name":"to","required":true}],"exit_1":""}]})";
    const auto with_operands = [](std::string_view operands, std::string_view exit_1) {
        return R"({"commands":[{"name":"go","operands":[)" + std::string(operands) +
               R"(],"exit_1":")" + std::string(exit_1) + R"("}]})";
    };
    EXPECT_EQ(broken(cli, with_operands(R"({"name":"to","required":true},)"
                                        R"({"name":"from","required":true})",
                                        "")),
              (Lines{"changed: commands[go].operands[from].place was 0, is 1",
                     "changed: commands[go].operands[to].place was 1, is 0"}));
    EXPECT_EQ(broken(cli, with_operands(R"({"name":"from","required":true},)"
                                        R"({"name":"to","required":false},)"
                                        R"({"name":"by","required":false})",
                                        "")),
              Lines{})
        << "one that may be left out, and a new one after the old";
    const std::string no = with_operands(R"({"name":"from","required":true},)"
                                         R"({"name":"to","required":true})",
                                         "no way there");
    EXPECT_EQ(broken(cli, no), Lines{"now exits 1: commands[go].exit_1: no way there"});
    EXPECT_EQ(broken(no, cli), Lines{});
}

} // namespace
} // namespace ulsp::test
