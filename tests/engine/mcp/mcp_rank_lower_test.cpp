// `index.rank_lower`: files that stay in the index with all their edges, and come after the
// rest in what a search finds.
#include "mcp_fixture.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <filesystem>
#include <string>
#include <string_view>

namespace {

namespace fs = std::filesystem;
using ulsp::test::spit;
using ulsp::test::ToolCall;

constexpr std::string_view setting = "[index]\nrank_lower = [\"legacy/\"]\n";

class EngineMcpRankLower : public ulsp::test::McpFixture {
protected:
    void SetUp() override {
        const std::string quote =
            "def quote_price(cart):\n    \"\"\"Says what a cart costs.\"\"\"\n"
            "    total = cart.sum()\n    return total\n";
        spit(repo() / "legacy/pricing.py", quote + "\n\ndef quote_price_in_guilders(cart):\n"
                                                   "    return quote_price(cart)\n");
        spit(repo() / "app/pricing.py", quote);
        // The old one is what everything calls.
        std::string desk = "from legacy.pricing import quote_price\n";
        for (int i = 0; i < 30; ++i) {
            desk += "\n\ndef desk_" + std::to_string(i) + "(cart):\n    return quote_price(cart)\n";
        }
        spit(repo() / "app/desk.py", desk);
        spit(repo() / "app/quote_price_label.py", "def quote_price_label():\n    return 1\n");
        on_extract_ = [this] { parsed_.fetch_add(1); };
    }

    std::string ask(const std::string& tool, const std::string& query) {
        return call(tool, R"({"query":")" + query + R"("})").text;
    }

    /// Which of the two the answer has first: "app", "legacy", or "" for neither.
    std::string first(const std::string& tool, const std::string& query,
                      std::string_view line = "") {
        const std::string text = ask(tool, query);
        const auto app = text.find("app/pricing.py" + std::string(line));
        const auto legacy = text.find("legacy/pricing.py" + std::string(line));
        return app == legacy ? "" : app < legacy ? "app" : "legacy";
    }

    /// The answer without the line that says how new the index is.
    std::string impact(const std::string& symbol) {
        std::string text = call("impact", R"({"handles":[")" + symbol + R"("]})").text;
        const auto at = text.find("index: epoch ");
        return at == std::string::npos ? text : text.erase(at, text.find('\n', at) - at);
    }

    std::atomic<int> parsed_ = 0;
};

TEST_F(EngineMcpRankLower, OfTwoFilesWithOneNameTheOtherComesFirst) {
    start();
    // What the setting is up against: how much a definition is used.
    EXPECT_EQ(first("search", "quote_price"), "legacy");
    EXPECT_EQ(first("explore", "quote_price"), "legacy");
    const auto impact_before = impact("legacy/pricing.py:quote_price");
    EXPECT_NE(impact_before.find("app/desk.py"), std::string::npos) << impact_before;

    write_file("ulsp.toml", std::string(setting));
    for (const std::string query : {"quote_price", "Quote Price", "quote_pric",
                                    "what says how much a cart costs", "quote_price desk_3"}) {
        SCOPED_TRACE(query);
        EXPECT_EQ(first("search", query), "app") << ask("search", query);
        EXPECT_EQ(first("explore", query), "app") << ask("explore", query);
        EXPECT_EQ(first("explore", query, "`**"), "app") << ask("explore", query);
    }
    EXPECT_EQ(impact("legacy/pricing.py:quote_price"), impact_before);
}

// The exact name comes before what is only like it, wherever it stands.
TEST_F(EngineMcpRankLower, AnExactNameOrItsFileStillFindsIt) {
    spit(repo() / "ulsp.toml", std::string(setting));
    spit(repo() / "app/other.py", "def quote_price_in_guilders_label():\n    return 1\n");
    start();
    for (const std::string tool : {"search", "explore"}) {
        SCOPED_TRACE(tool);
        const auto exact = ask(tool, "quote_price_in_guilders");
        EXPECT_LT(exact.find("legacy/pricing.py"), exact.find("app/other.py")) << exact;
        EXPECT_EQ(first(tool, "legacy/pricing.py:quote_price"), "legacy");
        EXPECT_EQ(first(tool, "legacy/pricing.py quote_price"), "legacy");
    }
}

// An edit of the setting is in the next answer, and nothing is parsed for it but the file it
// is written in: none for the local one, which no index has.
TEST_F(EngineMcpRankLower, AnEditedSettingChangesTheOrderWithoutAParse) {
    start();
    ASSERT_EQ(first("search", "quote_price"), "legacy");
    const int before = parsed_.load();
    fs::create_directories(repo() / ".ulsp");
    spit(repo() / ".ulsp/config.toml", std::string(setting));
    EXPECT_EQ(first("search", "quote_price"), "app");
    EXPECT_EQ(first("explore", "quote_price"), "app");
    EXPECT_EQ(parsed_.load(), before);
    spit(repo() / ".ulsp/config.toml", "[index]\nrank_lower = [\"app/\"]\n");
    EXPECT_EQ(first("search", "quote_price"), "legacy");
    fs::remove(repo() / ".ulsp/config.toml");
    EXPECT_EQ(first("explore", "quote_price"), "legacy");
    EXPECT_EQ(parsed_.load(), before);

    write_file("ulsp.toml", std::string(setting));
    EXPECT_EQ(first("search", "quote_price"), "app");
    EXPECT_LE(parsed_.load(), before + 1);
}

// It is the owner's own code: what nothing calls in it is still said.
TEST_F(EngineMcpRankLower, WhatNothingCallsThereIsStillUnreferenced) {
    spit(repo() / "ulsp.toml", std::string(setting));
    start();
    const auto r = call("map", R"({"mode":"unreferenced","focus":["legacy"]})");
    EXPECT_NE(r.text.find("quote_price_in_guilders"), std::string::npos) << r.text;
}

} // namespace
